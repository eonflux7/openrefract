// rend-rewrite M6.4: anti-aliasing; see AntiAliasing.h.
#include "AntiAliasing.h"

#include "../D3D9Off/Bridge.h"
#include "../External/smaa/AreaTex.h"
#include "../External/smaa/SearchTex.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace rendvk {
namespace aa {

namespace {

// The mip bias of surface textures while temporal is on: the history averages the jittered samples
// of a finer mip into a sharper texture than one sample of the coarser mip gives.
constexpr float kTemporalDetailBias = -0.5f;
// The jitter's sequence length.
constexpr uint32_t kJitterPhases = 8;
// SMAA T2x's two jitters in pixels, the image's offset with y down, and the subsampleIndices of the
// weights pass that go with each: the reference's table (SMAA.hlsl, @SUBSAMPLE_INDICES) gives the
// camera's jitter with y up, (0.25, -0.25) and (-0.25, 0.25), read as the image's offset. Read as
// the sample's place instead (the image moving the other way), the results were further from the
// converged temporal image in all four held views (M6.4 notes).
struct T2xPhase
{
    float jitter[2];
    float subsample[4];
};
constexpr T2xPhase kT2xPhases[2] = {
    {{0.25f, 0.25f}, {1.0f, 1.0f, 1.0f, 0.0f}},
    {{-0.25f, -0.25f}, {2.0f, 2.0f, 2.0f, 0.0f}},
};

// Shaders/temporal.slang, Push.
struct TemporalPush
{
    uint32_t colour;
    uint32_t motion;
    uint32_t mask;
    uint32_t history;   // the last frame's
    uint32_t sampler;   // linear, clamped
    uint32_t flags;     // kHistoryValid
    float jitter[2];    // pixels
    float target[4];    // width, height, 1 / width, 1 / height
};
constexpr uint32_t kHistoryValid = 1;

// Shaders/smaa.slang, Push.
struct SmaaPush
{
    uint32_t colour;      // the tonemapped image, gamma-encoded (edge detection)
    uint32_t colourSrgb;  // the same through its sRGB view (blending, in linear)
    uint32_t edges;
    uint32_t weights;
    uint32_t area;
    uint32_t search;
    uint32_t linearSampler;
    uint32_t pointSampler;
    uint32_t motion;
    uint32_t mask;
    uint32_t depth;       // the predication's input
    uint32_t current;     // T2x: this frame's result, sRGB view
    uint32_t previous;    // T2x: the last frame's, sRGB view
    uint32_t flags;       // kPreviousValid
    float depthRange[2];  // near, far
    float metrics[4];     // 1 / width, 1 / height, width, height (SMAA_RT_METRICS)
    float subsample[4];   // the weights pass's subsampleIndices
};
static_assert(sizeof(SmaaPush) == 96, "SmaaPush: Shaders/smaa.slang, Push");
constexpr uint32_t kPreviousValid = 1;

// Shaders/sharpen.slang, Push.
struct SharpenPush
{
    uint32_t colour;
    float amount;
    int32_t last[2];
};

struct State
{
    Mode mode = Mode::off;
    Mode applied = Mode::off;  // what beginFrame last applied
    float sharpen = kDefaultSharpen;
    float sharpenApplied = kDefaultSharpen;  // this frame's
    uint32_t phase = 0;
    float jitter[2] = {0.0f, 0.0f};

    bool prepared = false;
    gfx::Pipeline resolve;
    gfx::Pipeline edges;
    gfx::Pipeline weights;
    gfx::Pipeline blend;
    gfx::Pipeline blendT2x;
    gfx::Pipeline resolveT2x;
    gfx::Pipeline sharpenToSwapchain;
    uint32_t linearSampler = 0;
    uint32_t pointSampler = 0;
    gfx::Texture area;
    gfx::Texture search;

    // Temporal: two histories, written in turn.
    gfx::Texture history[2];
    uint32_t current = 0;  // the one written last
    bool historyValid = false;
    // SMAA's targets.
    gfx::Texture smaaColour;
    gfx::Texture smaaEdges;
    gfx::Texture smaaWeights;
    // SMAA T2x's results, written in turn.
    gfx::Texture t2x[2];
    uint32_t t2xCurrent = 0;  // the one written last
    bool t2xValid = false;
    // The sharpening's input.
    gfx::Texture sharpenInput;
    // What tonemapTarget() returned this frame.
    gfx::Texture tonemapped;
    uint32_t width = 0;   // the size the targets were made at
    uint32_t height = 0;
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
    std::fprintf(stderr, "[rend-vk] anti-aliasing: %s (logged once)\n", what);
    std::fflush(stderr);
}

// The radical inverse of `index` in `base`: the Halton sequence's point.
float halton(uint32_t index, uint32_t base)
{
    float f = 1.0f, r = 0.0f;
    while (index > 0)
    {
        f /= float(base);
        r += f * float(index % base);
        index /= base;
    }
    return r;
}

void destroyTargets(gfx::Device& device)
{
    State& s = state();
    for (gfx::Texture& t : s.history)
    {
        device.destroy(t);
        t = gfx::Texture();
    }
    for (gfx::Texture* t : {&s.smaaColour, &s.smaaEdges, &s.smaaWeights, &s.t2x[0], &s.t2x[1], &s.sharpenInput})
    {
        device.destroy(*t);
        *t = gfx::Texture();
    }
    s.historyValid = false;
    s.t2xValid = false;
    s.width = s.height = 0;
}

gfx::Texture makeTarget(gfx::Device& device, gfx::Format format, uint32_t width, uint32_t height, const char* name,
                        bool srgbView = false)
{
    gfx::TextureDesc d;
    d.srgbView = srgbView;
    d.format = format;
    d.usage = gfx::TextureUsage::colorTarget | gfx::TextureUsage::sampled;
    d.width = width;
    d.height = height;
    d.name = name;
    return device.createTexture(d);
}

bool sharpens(Mode mode, float amount)
{
    return (mode == Mode::temporal || mode == Mode::smaaT2x) && amount > 0.0f;
}

bool usesSmaa(Mode mode)
{
    return mode == Mode::smaa || mode == Mode::smaaT2x;
}

// Makes the current mode's targets at `width` by `height`, dropping those of another size (beginFrame
// drops the other modes'). False if one could not be made (logged by the graphics layer).
bool prepareTargets(gfx::Device& device, uint32_t width, uint32_t height)
{
    State& s = state();
    if (s.width != width || s.height != height)
        destroyTargets(device);
    s.width = width;
    s.height = height;
    bool ok = true;
    if (s.mode == Mode::temporal)
    {
        if (!s.history[0])
        {
            s.history[0] = makeTarget(device, gfx::Format::rgba16Float, width, height, "temporal history 0");
            s.history[1] = makeTarget(device, gfx::Format::rgba16Float, width, height, "temporal history 1");
            s.historyValid = false;
        }
        ok = ok && s.history[0] && s.history[1];
    }
    if (usesSmaa(s.mode))
    {
        if (!s.smaaColour)
        {
            s.smaaColour = makeTarget(device, device.swapchainFormat(), width, height, "smaa colour", true);
            s.smaaEdges = makeTarget(device, gfx::Format::rg8Unorm, width, height, "smaa edges");
            s.smaaWeights = makeTarget(device, gfx::Format::rgba8Unorm, width, height, "smaa weights");
        }
        ok = ok && s.smaaColour && s.smaaEdges && s.smaaWeights &&
             device.descriptor(s.smaaColour, gfx::TextureView::srgb);
    }
    if (s.mode == Mode::smaaT2x)
    {
        if (!s.t2x[0])
        {
            s.t2x[0] = makeTarget(device, device.swapchainFormat(), width, height, "smaa t2x 0", true);
            s.t2x[1] = makeTarget(device, device.swapchainFormat(), width, height, "smaa t2x 1", true);
            s.t2xValid = false;
        }
        ok = ok && s.t2x[0] && s.t2x[1] && device.descriptor(s.t2x[0], gfx::TextureView::srgb) &&
             device.descriptor(s.t2x[1], gfx::TextureView::srgb);
    }
    if (sharpens(s.mode, s.sharpenApplied))
    {
        if (!s.sharpenInput)
            s.sharpenInput = makeTarget(device, device.swapchainFormat(), width, height, "sharpen input");
        ok = ok && s.sharpenInput;
    }
    return ok;
}

// A pass of one fullscreen triangle into `target` (the swapchain when null).
bool fullscreen(gfx::CommandList& cmd, const char* name, gfx::Texture target, bool clear, gfx::Pipeline pipeline,
                const void* push, uint32_t pushBytes)
{
    gfx::PassDesc pass;
    pass.name = name;
    pass.colourCount = 1;
    if (target)
        pass.colour[0].texture = target;
    else
        pass.colour[0].swapchain = true;
    pass.colour[0].load = clear ? gfx::LoadOp::clear : gfx::LoadOp::discard;
    if (!cmd.beginPass(pass))
    {
        cmd.endPass();  // the window has no area, or logged by the graphics layer
        return false;
    }
    cmd.setPipeline(pipeline);
    cmd.pushConstants(push, pushBytes);
    cmd.draw(3);
    cmd.endPass();
    return true;
}

} // namespace

const char* name(Mode mode)
{
    switch (mode)
    {
    case Mode::off: return "off";
    case Mode::smaa: return "smaa";
    case Mode::smaaT2x: return "smaa-t2x";
    case Mode::temporal: return "temporal";
    }
    return "?";
}

bool parse(const char* text, Mode& mode)
{
    for (Mode m : {Mode::off, Mode::smaa, Mode::smaaT2x, Mode::temporal})
        if (text && std::strcmp(text, name(m)) == 0)
        {
            mode = m;
            return true;
        }
    return false;
}

Mode mode()
{
    return state().mode;
}

void setMode(Mode mode)
{
    State& s = state();
    if (s.mode == mode)
        return;
    s.mode = mode;
    std::fprintf(stderr, "[rend-vk] anti-aliasing: %s\n", name(mode));
    std::fflush(stderr);
}

float sharpen()
{
    return state().sharpen;
}

void setSharpen(float amount)
{
    State& s = state();
    if (!(amount == amount))
        amount = 0.0f;  // NaN
    amount = std::min(std::max(amount, 0.0f), 1.0f);
    if (s.sharpen == amount)
        return;
    s.sharpen = amount;
    std::fprintf(stderr, "[rend-vk] anti-aliasing: sharpen %.2f\n", amount);
    std::fflush(stderr);
}

void beginFrame()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (device && s.applied != s.mode)
    {
        device->setDetailBias(s.mode == Mode::temporal ? kTemporalDetailBias : 0.0f);
        destroyTargets(*device);
        s.applied = s.mode;
    }
    if (device && sharpens(s.mode, s.sharpenApplied) && !sharpens(s.mode, s.sharpen))
    {
        device->destroy(s.sharpenInput);
        s.sharpenInput = gfx::Texture();
    }
    s.sharpenApplied = s.sharpen;
    s.tonemapped = gfx::Texture();
    if (s.mode == Mode::temporal)
    {
        s.phase = (s.phase + 1) % kJitterPhases;
        s.jitter[0] = halton(s.phase + 1, 2) - 0.5f;
        s.jitter[1] = halton(s.phase + 1, 3) - 0.5f;
    }
    else if (s.mode == Mode::smaaT2x)
    {
        s.phase = (s.phase + 1) % 2;
        s.jitter[0] = kT2xPhases[s.phase].jitter[0];
        s.jitter[1] = kT2xPhases[s.phase].jitter[1];
    }
    else
    {
        s.jitter[0] = s.jitter[1] = 0.0f;
    }
}

void jitter(float& x, float& y)
{
    const State& s = state();
    x = s.jitter[0];
    y = s.jitter[1];
}

uint32_t ditherPhases()
{
    switch (state().mode)
    {
    case Mode::temporal: return 16;
    case Mode::smaaT2x: return 2;
    default: return 1;
    }
}

gfx::Texture resolve(gfx::CommandList& cmd, const FrameInputs& in)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.mode != Mode::temporal || !device || !s.resolve)
        return in.colour;
    if (!prepareTargets(*device, in.width, in.height))
    {
        static bool logged = false;
        logOnce(logged, "the temporal history could not be made; the scene is not resolved");
        return in.colour;
    }
    const uint32_t previous = s.current;
    const uint32_t next = 1 - s.current;
    TemporalPush push{};
    push.colour = device->descriptor(in.colour);
    push.motion = device->descriptor(in.motion);
    push.mask = device->descriptor(in.mask);
    push.history = device->descriptor(s.history[previous]);
    push.sampler = s.linearSampler;
    push.flags = s.historyValid && !in.reset ? kHistoryValid : 0u;
    push.jitter[0] = in.jitter[0];
    push.jitter[1] = in.jitter[1];
    push.target[0] = float(in.width);
    push.target[1] = float(in.height);
    push.target[2] = 1.0f / float(in.width);
    push.target[3] = 1.0f / float(in.height);
    if (!fullscreen(cmd, "temporal resolve", s.history[next], false, s.resolve, &push, sizeof(push)))
        return in.colour;
    s.current = next;
    s.historyValid = true;
    return s.history[next];
}

gfx::Texture tonemapTarget(uint32_t width, uint32_t height)
{
    State& s = state();
    s.tonemapped = gfx::Texture();
    gfx::Device* const device = bridge::device();
    if (!device)
        return gfx::Texture();
    const bool smaa = usesSmaa(s.mode);
    if (smaa && (!s.edges || !s.weights || !s.blend || !s.blendT2x || !s.resolveT2x || !s.area || !s.search))
        return gfx::Texture();  // logged by prepare or the graphics layer
    const bool sharpen = sharpens(s.mode, s.sharpenApplied) && s.sharpenToSwapchain;
    if (!smaa && !sharpen)
        return gfx::Texture();
    if (!prepareTargets(*device, width, height))
    {
        static bool logged = false;
        logOnce(logged, "the targets after the tonemap could not be made; SMAA and the sharpening are not applied");
        return gfx::Texture();
    }
    s.tonemapped = smaa ? s.smaaColour : s.sharpenInput;
    return s.tonemapped;
}

void finish(gfx::CommandList& cmd, const FrameInputs& in)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || !s.tonemapped)
        return;
    // Where the last of SMAA's passes writes: the sharpening's input, or the swapchain (or the output).
    const bool sharpen = s.sharpenInput && sharpens(s.mode, s.sharpenApplied);
    if (usesSmaa(s.mode))
    {
        const bool t2x = s.mode == Mode::smaaT2x;
        const uint32_t previous = s.t2xCurrent;
        const uint32_t next = 1 - s.t2xCurrent;
        SmaaPush push{};
        push.colour = device->descriptor(s.smaaColour);
        push.colourSrgb = device->descriptor(s.smaaColour, gfx::TextureView::srgb);
        push.edges = device->descriptor(s.smaaEdges);
        push.weights = device->descriptor(s.smaaWeights);
        push.area = device->descriptor(s.area);
        push.search = device->descriptor(s.search);
        push.linearSampler = s.linearSampler;
        push.pointSampler = s.pointSampler;
        push.motion = device->descriptor(in.motion);
        push.mask = device->descriptor(in.mask);
        push.depth = device->descriptor(in.depth);
        push.depthRange[0] = in.nearPlane;
        push.depthRange[1] = in.farPlane;
        push.metrics[0] = 1.0f / float(s.width);
        push.metrics[1] = 1.0f / float(s.height);
        push.metrics[2] = float(s.width);
        push.metrics[3] = float(s.height);
        if (t2x)
        {
            push.current = device->descriptor(s.t2x[next], gfx::TextureView::srgb);
            push.previous = device->descriptor(s.t2x[previous], gfx::TextureView::srgb);
            push.flags = s.t2xValid && !in.reset ? kPreviousValid : 0u;
            std::memcpy(push.subsample, kT2xPhases[s.phase].subsample, sizeof(push.subsample));
        }
        // The edges and weights are cleared: their passes discard the pixels without an edge.
        if (!fullscreen(cmd, "smaa edges", s.smaaEdges, true, s.edges, &push, sizeof(push)) ||
            !fullscreen(cmd, "smaa weights", s.smaaWeights, true, s.weights, &push, sizeof(push)))
            return;
        const gfx::Texture out = sharpen ? s.sharpenInput : in.output;
        if (!t2x)
        {
            fullscreen(cmd, "smaa blend", out, false, s.blend, &push, sizeof(push));
            return;  // SMAA alone is not sharpened
        }
        if (!fullscreen(cmd, "smaa blend", s.t2x[next], false, s.blendT2x, &push, sizeof(push)))
            return;
        s.t2xCurrent = next;
        s.t2xValid = true;
        if (!fullscreen(cmd, "smaa t2x resolve", out, false, s.resolveT2x, &push, sizeof(push)))
            return;
    }
    if (!sharpen)
        return;
    SharpenPush push{};
    push.colour = device->descriptor(s.sharpenInput);
    push.amount = s.sharpenApplied;
    push.last[0] = int32_t(s.width) - 1;
    push.last[1] = int32_t(s.height) - 1;
    fullscreen(cmd, "sharpen", in.output, false, s.sharpenToSwapchain, &push, sizeof(push));
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.prepared || !device)
        return;
    s.prepared = true;
    // The setting a run starts with, for runs that do not set the console row.
    static bool fromEnvironment = false;
    if (!fromEnvironment)
    {
        fromEnvironment = true;
        Mode m;
        if (const char* env = std::getenv("BF2_REND_VK_ANTI_ALIASING"))
        {
            if (parse(env, m))
                setMode(m);
            else
                std::fprintf(stderr, "[rend-vk] anti-aliasing: BF2_REND_VK_ANTI_ALIASING=%s is not off, smaa, "
                             "smaa-t2x or temporal; ignored\n", env);
        }
    }

    gfx::PipelineDesc pd;
    pd.name = "temporal resolve";
    pd.module = "temporal";
    pd.vertexEntry = "fullscreenVs";
    pd.fragmentEntry = "resolvePs";
    pd.colourCount = 1;
    pd.colourFormats[0] = gfx::Format::rgba16Float;
    s.resolve = device->createPipeline(pd);

    const gfx::TextureUsage targetUsage = gfx::TextureUsage::colorTarget | gfx::TextureUsage::sampled;
    if (device->supports(gfx::Format::rg8Unorm, targetUsage))
    {
        pd.name = "smaa edges";
        pd.module = "smaa";
        pd.vertexEntry = "edgeVs";
        pd.fragmentEntry = "edgePs";
        pd.colourFormats[0] = gfx::Format::rg8Unorm;
        s.edges = device->createPipeline(pd);
        pd.name = "smaa weights";
        pd.vertexEntry = "weightVs";
        pd.fragmentEntry = "weightPs";
        pd.colourFormats[0] = gfx::Format::rgba8Unorm;
        s.weights = device->createPipeline(pd);
        pd.name = "smaa blend";
        pd.vertexEntry = "blendVs";
        pd.fragmentEntry = "blendPs";
        pd.colourFormats[0] = device->swapchainFormat();
        s.blend = device->createPipeline(pd);
        pd.name = "smaa t2x blend";
        pd.fragmentEntry = "blendT2xPs";
        s.blendT2x = device->createPipeline(pd);
        pd.name = "smaa t2x resolve";
        pd.fragmentEntry = "resolvePs";
        s.resolveT2x = device->createPipeline(pd);
    }
    else
    {
        std::fprintf(stderr, "[rend-vk] anti-aliasing: the GPU cannot draw into RG8; SMAA is not offered\n");
        std::fflush(stderr);
    }
    pd.name = "sharpen";
    pd.module = "sharpen";
    pd.vertexEntry = "fullscreenVs";
    pd.fragmentEntry = "sharpenPs";
    pd.colourFormats[0] = device->swapchainFormat();
    s.sharpenToSwapchain = device->createPipeline(pd);

    gfx::SamplerDesc linear;
    linear.mipFilter = gfx::MipFilter::none;
    linear.addressU = linear.addressV = linear.addressW = gfx::AddressMode::clamp;
    s.linearSampler = device->sampler(linear);
    gfx::SamplerDesc point = linear;
    point.magFilter = point.minFilter = gfx::Filter::nearest;
    s.pointSampler = device->sampler(point);

    // SMAA's precomputed textures, from the reference's headers: the area texture's two channels
    // and the search texture's one.
    gfx::TextureDesc area;
    area.format = gfx::Format::rg8Unorm;
    area.width = AREATEX_WIDTH;
    area.height = AREATEX_HEIGHT;
    area.name = "smaa area";
    s.area = device->createTexture(area);
    if (s.area)
        device->upload(s.area, 0, 0, areaTexBytes, AREATEX_PITCH);
    gfx::TextureDesc search;
    search.format = gfx::Format::r8Unorm;
    search.width = SEARCHTEX_WIDTH;
    search.height = SEARCHTEX_HEIGHT;
    search.name = "smaa search";
    s.search = device->createTexture(search);
    if (s.search)
        device->upload(s.search, 0, 0, searchTexBytes, SEARCHTEX_PITCH);
}

void release()
{
    State& s = state();
    if (gfx::Device* const device = bridge::device())
    {
        destroyTargets(*device);
        device->destroy(s.area);
        device->destroy(s.search);
    }
    s.area = s.search = gfx::Texture();
    // Pipelines and samplers live as long as the device; a new device makes them again.
    s.prepared = false;
    s.resolve = s.edges = s.weights = s.blend = s.blendT2x = s.resolveT2x = s.sharpenToSwapchain = gfx::Pipeline();
    s.applied = Mode::off;
}

} // namespace aa
} // namespace rendvk
