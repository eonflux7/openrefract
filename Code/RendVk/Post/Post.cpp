// rend-rewrite M6.10: the bloom, the screen effects and the tonemap; see Post.h. Shaders/post.slang.
#include "Post.h"

#include "../D3D9Off/Bridge.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace rendvk {
namespace post {

namespace {

// The chain's levels: the first at half the scene's size, each next one half again (at 1080p down
// to 30 by 17).
constexpr uint32_t kLevels = 6;
// The bloom's start share, and the tonemap's start look (M6.10 notes).
constexpr float kBloomShare = 0.04f;
constexpr Look kLook = {1.0f, 0.0f, 1.1f, 1.15f};

// post.slang, Push: one block for every entry point.
struct Push
{
    uint32_t source;   // down: the level above; up: the level below; tonemap: the scene; feed: its input
    uint32_t bloom;    // tonemap: the chain's top level
    uint32_t blur;     // tonemap: the concussion's blur (the chain's second level)
    uint32_t sampler;  // linear, clamped
    float texel[4];    // xy: one texel of `source` in its uv; zw: the target's size in pixels
    float effect[4];   // tonemap: bloom share, concussion strength, seconds, 1 / levels
                       // feed: strength, noise, seconds, frame (as a float)
    float feed[4];     // feed: bands, roll, tear, floor
    float tint[4];     // feed: the tint (rgb)
    float look[4];     // tonemap: slope, offset, power, saturation
};
static_assert(sizeof(Push) <= 128, "push constants");

struct State
{
    bool prepared = false;
    gfx::Pipeline downFirst;  // the first level, from the scene, brightness-weighted
    gfx::Pipeline down;
    gfx::Pipeline up;         // additive into the level above
    gfx::Pipeline tonemap;    // into the swapchain or a target of its format
    gfx::Pipeline feed;
    uint32_t linearSampler = 0;

    gfx::Texture levels[kLevels];
    uint32_t levelWidth[kLevels] = {};
    uint32_t levelHeight[kLevels] = {};
    uint32_t sceneWidth = 0, sceneHeight = 0;
    gfx::Texture feedInput;
    uint32_t feedWidth = 0, feedHeight = 0;

    float concussion = 0.0f;
    Feed feedSettings;
    bool feedThisFrame = false;  // output() handed out the feed's input this frame
    float bloomShare = kBloomShare;
    Look lookSettings = kLook;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    uint32_t frame = 0;
};

State& state()
{
    static State s;
    return s;
}

void logOnce(bool& logged, const char* what)
{
    if (logged)
        return;
    logged = true;
    std::fprintf(stderr, "[rend-vk] post: %s (logged once)\n", what);
    std::fflush(stderr);
}

float seconds()
{
    // Wrapped at an hour, so the shaders' float keeps its precision.
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - state().start).count();
    return static_cast<float>(std::fmod(t, 3600.0));
}

gfx::Texture makeTarget(gfx::Device& device, gfx::Format format, uint32_t width, uint32_t height, const char* name)
{
    gfx::TextureDesc d;
    d.format = format;
    d.usage = gfx::TextureUsage::colorTarget | gfx::TextureUsage::sampled;
    d.width = width;
    d.height = height;
    d.name = name;
    return device.createTexture(d);
}

void destroyLevels(gfx::Device& device)
{
    State& s = state();
    for (gfx::Texture& t : s.levels)
    {
        device.destroy(t);
        t = gfx::Texture();
    }
    s.sceneWidth = s.sceneHeight = 0;
}

// The chain's levels for a scene of `width` by `height`. False if one could not be made.
bool prepareLevels(gfx::Device& device, uint32_t width, uint32_t height)
{
    State& s = state();
    if (s.sceneWidth == width && s.sceneHeight == height && s.levels[0])
        return true;
    destroyLevels(device);
    static const char* const names[kLevels] = {"bloom 1/2", "bloom 1/4", "bloom 1/8", "bloom 1/16", "bloom 1/32",
                                               "bloom 1/64"};
    uint32_t w = width, h = height;
    for (uint32_t i = 0; i < kLevels; ++i)
    {
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
        s.levels[i] = makeTarget(device, gfx::Format::rgba16Float, w, h, names[i]);
        s.levelWidth[i] = w;
        s.levelHeight[i] = h;
        if (!s.levels[i])
        {
            destroyLevels(device);
            return false;
        }
    }
    s.sceneWidth = width;
    s.sceneHeight = height;
    return true;
}

// A pass of one fullscreen triangle into `target` (the swapchain when null).
bool fullscreen(gfx::CommandList& cmd, const char* name, gfx::Texture target, gfx::Pipeline pipeline,
                const Push& push, gfx::LoadOp load = gfx::LoadOp::discard)
{
    gfx::PassDesc pass;
    pass.name = name;
    pass.colourCount = 1;
    if (target)
        pass.colour[0].texture = target;
    else
        pass.colour[0].swapchain = true;
    pass.colour[0].load = load;
    if (!cmd.beginPass(pass))
    {
        cmd.endPass();  // the window has no area, or logged by the graphics layer
        return false;
    }
    cmd.setPipeline(pipeline);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3);
    cmd.endPass();
    return true;
}

// The bloom chain from `scene`. False (logged once) if it could not run; the tonemap then reads no
// bloom.
bool runChain(gfx::CommandList& cmd, gfx::Device& device, gfx::Texture scene, uint32_t width, uint32_t height)
{
    State& s = state();
    if (!prepareLevels(device, width, height))
    {
        static bool logged = false;
        logOnce(logged, "the bloom's levels could not be made; no bloom and no concussion blur");
        return false;
    }
    Push push{};
    push.sampler = s.linearSampler;
    // Down: each level from the one above.
    for (uint32_t i = 0; i < kLevels; ++i)
    {
        const bool first = i == 0;
        const uint32_t sw = first ? width : s.levelWidth[i - 1];
        const uint32_t sh = first ? height : s.levelHeight[i - 1];
        push.source = device.descriptor(first ? scene : s.levels[i - 1]);
        push.texel[0] = 1.0f / float(sw);
        push.texel[1] = 1.0f / float(sh);
        push.texel[2] = float(s.levelWidth[i]);
        push.texel[3] = float(s.levelHeight[i]);
        if (!fullscreen(cmd, first ? "bloom down first" : "bloom down", s.levels[i], first ? s.downFirst : s.down,
                        push))
            return false;
    }
    // Up: each level adds the one below, already summed, with a tent.
    for (uint32_t i = kLevels - 1; i-- > 0;)
    {
        push.source = device.descriptor(s.levels[i + 1]);
        push.texel[0] = 1.0f / float(s.levelWidth[i + 1]);
        push.texel[1] = 1.0f / float(s.levelHeight[i + 1]);
        push.texel[2] = float(s.levelWidth[i]);
        push.texel[3] = float(s.levelHeight[i]);
        if (!fullscreen(cmd, "bloom up", s.levels[i], s.up, push, gfx::LoadOp::load))  // adds to the down pass
            return false;
    }
    return true;
}

} // namespace

void setConcussion(float strength)
{
    state().concussion = std::min(std::max(strength, 0.0f), 1.0f);
}

void setFeed(const Feed& feed)
{
    state().feedSettings = feed;
}

void setBloom(float share)
{
    state().bloomShare = std::min(std::max(share, 0.0f), 1.0f);
}

float bloom()
{
    return state().bloomShare;
}

void setLook(const Look& look)
{
    state().lookSettings = look;
}

const Look& look()
{
    return state().lookSettings;
}

gfx::Texture output(uint32_t width, uint32_t height)
{
    State& s = state();
    s.feedThisFrame = false;
    gfx::Device* const device = bridge::device();
    if (!device || s.feedSettings.strength <= 0.0f || !s.feed)
        return gfx::Texture();
    if (s.feedWidth != width || s.feedHeight != height || !s.feedInput)
    {
        device->destroy(s.feedInput);
        s.feedInput = makeTarget(*device, device->swapchainFormat(), width, height, "camera feed input");
        s.feedWidth = width;
        s.feedHeight = height;
        if (!s.feedInput)
        {
            static bool logged = false;
            logOnce(logged, "the camera feed's input could not be made; the feed is not drawn");
            return gfx::Texture();
        }
    }
    s.feedThisFrame = true;
    return s.feedInput;
}

bool tonemap(gfx::CommandList& cmd, gfx::Texture scene, uint32_t width, uint32_t height, gfx::Texture target)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || !s.tonemap)
        return false;
    const bool chain = (s.bloomShare > 0.0f || s.concussion > 0.0f) && s.downFirst &&
                       runChain(cmd, *device, scene, width, height);
    Push push{};
    push.source = device->descriptor(scene);
    push.bloom = chain ? device->descriptor(s.levels[0]) : push.source;
    push.blur = chain ? device->descriptor(s.levels[1]) : push.source;
    push.sampler = s.linearSampler;
    push.texel[0] = 1.0f / float(width);
    push.texel[1] = 1.0f / float(height);
    push.texel[2] = float(width);
    push.texel[3] = float(height);
    push.effect[0] = chain ? s.bloomShare : 0.0f;
    push.effect[1] = s.concussion;
    push.effect[2] = seconds();
    push.effect[3] = 1.0f / float(kLevels);
    push.look[0] = s.lookSettings.slope;
    push.look[1] = s.lookSettings.offset;
    push.look[2] = s.lookSettings.power;
    push.look[3] = s.lookSettings.saturation;
    return fullscreen(cmd, "tonemap", target, s.tonemap, push);
}

void end(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (device && s.feedThisFrame && s.feedInput)
    {
        const Feed& f = s.feedSettings;
        Push push{};
        push.source = device->descriptor(s.feedInput);
        push.sampler = s.linearSampler;
        push.texel[0] = 1.0f / float(s.feedWidth);
        push.texel[1] = 1.0f / float(s.feedHeight);
        push.texel[2] = float(s.feedWidth);
        push.texel[3] = float(s.feedHeight);
        push.effect[0] = std::min(f.strength, 1.0f);
        push.effect[1] = std::min(std::max(f.noise, 0.0f), 1.0f);
        push.effect[2] = seconds();
        push.effect[3] = float(s.frame % 4096u);
        push.feed[0] = f.bands;
        push.feed[1] = f.roll;
        push.feed[2] = f.tear;
        push.feed[3] = std::min(std::max(f.floor, 0.0f), 1.0f);
        push.tint[0] = f.tint[0];
        push.tint[1] = f.tint[1];
        push.tint[2] = f.tint[2];
        fullscreen(cmd, "camera feed", gfx::Texture(), s.feed, push);
    }
    ++s.frame;
    s.feedThisFrame = false;
    s.concussion = 0.0f;
    s.feedSettings = Feed{};
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.prepared || !device)
        return;
    s.prepared = true;
    static bool fromEnvironment = false;
    if (!fromEnvironment)
    {
        fromEnvironment = true;
        if (const char* v = std::getenv("BF2_REND_VK_BLOOM"))
        {
            setBloom(static_cast<float>(std::atof(v)));
            std::fprintf(stderr, "[rend-vk] post: bloom share %.3f (BF2_REND_VK_BLOOM)\n", s.bloomShare);
        }
        if (const char* v = std::getenv("BF2_REND_VK_LOOK"))
        {
            Look l;
            if (std::sscanf(v, "%f,%f,%f,%f", &l.slope, &l.offset, &l.power, &l.saturation) == 4)
            {
                setLook(l);
                std::fprintf(stderr, "[rend-vk] post: look slope %.3f offset %.3f power %.3f saturation %.3f "
                             "(BF2_REND_VK_LOOK)\n", l.slope, l.offset, l.power, l.saturation);
            }
            else
                std::fprintf(stderr, "[rend-vk] post: BF2_REND_VK_LOOK=%s is not slope,offset,power,saturation; "
                             "ignored\n", v);
        }
        std::fflush(stderr);
    }

    gfx::PipelineDesc pd;
    pd.module = "post";
    pd.vertexEntry = "fullscreenVs";
    pd.colourCount = 1;
    pd.colourFormats[0] = gfx::Format::rgba16Float;
    pd.name = "bloom down first";
    pd.fragmentEntry = "downFirstPs";
    s.downFirst = device->createPipeline(pd);
    pd.name = "bloom down";
    pd.fragmentEntry = "downPs";
    s.down = device->createPipeline(pd);
    pd.name = "bloom up";
    pd.fragmentEntry = "upPs";
    gfx::BlendState& b = pd.blend[0];
    b.enable = true;
    b.srcColour = b.dstColour = gfx::BlendFactor::one;
    b.srcAlpha = b.dstAlpha = gfx::BlendFactor::one;
    s.up = device->createPipeline(pd);
    b = gfx::BlendState();
    pd.colourFormats[0] = device->swapchainFormat();
    pd.name = "tonemap";
    pd.fragmentEntry = "tonemapPs";
    s.tonemap = device->createPipeline(pd);
    pd.name = "camera feed";
    pd.fragmentEntry = "feedPs";
    s.feed = device->createPipeline(pd);

    gfx::SamplerDesc linear;
    linear.mipFilter = gfx::MipFilter::none;
    linear.addressU = linear.addressV = linear.addressW = gfx::AddressMode::clamp;
    s.linearSampler = device->sampler(linear);
}

void release()
{
    State& s = state();
    if (gfx::Device* const device = bridge::device())
    {
        destroyLevels(*device);
        device->destroy(s.feedInput);
    }
    s.feedInput = gfx::Texture();
    s.feedWidth = s.feedHeight = 0;
    // Pipelines and samplers live as long as the device; a new device makes them again.
    s.prepared = false;
    s.downFirst = s.down = s.up = s.tonemap = s.feed = gfx::Pipeline();
}

} // namespace post
} // namespace rendvk
