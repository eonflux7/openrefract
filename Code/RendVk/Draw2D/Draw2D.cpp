// rend-rewrite M1.4: the 2D draw helper; see Draw2D.h.
#include "Draw2D.h"

#include "../D3D9Off/Bridge.h"
#include "../Scene/Scene.h"
#include "../Screen/Screen.h"
#include "../Gfx/Device.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace rendvk {
namespace draw2d {

namespace {

// Shaders/ui.slang, Push. The second layer shares texGenT's place: a draw has one or the other.
struct Layer2Push
{
    uint32_t texture;
    uint32_t combine;  // Layer2
    float mix;
    uint32_t unused;
};

struct Push
{
    float column[4][4];
    float colour[4];
    float texGenS[4];
    union
    {
        float texGenT[4];
        Layer2Push layer2;
    };
    uint32_t texture;
    uint32_t sampler;
    uint32_t flags;
    uint32_t alphaTest;
};
static_assert(sizeof(Push) == 128, "Push fills the push constant range");

// The clip (Draw2D.h). A zero viewport width means the whole back buffer.
struct Clip
{
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    bool scissor = false;
    gfx::Rect scissorRect;
    Masking masking;
};
Clip g_clip;
bool g_passOpen = false;

// Logs `what` once.
void logOnce(bool& logged, const char* what)
{
    if (logged)
        return;
    logged = true;
    std::fprintf(stderr, "[rend-vk] draw2d: %s (logged once)\n", what);
    std::fflush(stderr);
}

void endPass()
{
    if (!g_passOpen)
        return;
    g_passOpen = false;
    if (gfx::CommandList* cmd = screen::begin())
        cmd->endPass();
}

// The frame's command list with the 2D pass open on the back buffer and the screen's depth target,
// loading what they hold; null while the screen is closed.
gfx::CommandList* pass()
{
    gfx::CommandList* cmd = screen::begin();
    if (!cmd)
        return nullptr;
    if (g_passOpen)
        return cmd;
    screen::holdPass(&endPass);  // ends another holder's pass first
    gfx::PassDesc desc;
    desc.name = "2d";
    desc.colourCount = 1;
    desc.colour[0].swapchain = true;
    desc.depth.texture = screen::depth();
    cmd->beginPass(desc);  // a skipped pass (no swapchain image) still counts as open
    g_passOpen = true;
    return cmd;
}

// The viewport as it applies: the clip's, or the whole back buffer.
void currentViewport(int32_t& x, int32_t& y, uint32_t& width, uint32_t& height)
{
    if (g_clip.width && g_clip.height)
    {
        x = g_clip.x;
        y = g_clip.y;
        width = g_clip.width;
        height = g_clip.height;
        return;
    }
    x = y = 0;
    screen::size(width, height);
}

bool hasStencil(gfx::Format depth)
{
    return depth == gfx::Format::d24UnormS8 || depth == gfx::Format::d32FloatS8;
}

// The pipeline of a draw of `d`'s state and topology under the stencil mask and colour writes `m`.
gfx::PipelineDesc describe(const Draw& d, const Masking& m, gfx::Topology topology)
{
    gfx::PipelineDesc pd;
    pd.name = "ui";
    pd.module = "ui";
    // Every draw's vertices are LayeredVertex in the frame's memory.
    pd.bindingCount = 1;
    pd.bindings[0].stride = sizeof(LayeredVertex);
    pd.attributeCount = 4;
    pd.attributes[0] = {0, 0, gfx::VertexFormat::float3, 0};
    pd.attributes[1] = {1, 0, gfx::VertexFormat::bgra8Unorm, 12};
    pd.attributes[2] = {2, 0, gfx::VertexFormat::float2, 16};
    pd.attributes[3] = {3, 0, gfx::VertexFormat::float2, 24};
    pd.topology = topology;
    pd.cull = d.cull;
    pd.frontFace = gfx::FrontFace::clockwise;  // D3D9's
    pd.blend[0] = d.blend;
    pd.blend[0].writeMask = m.colourWrites ? gfx::kWriteAll : 0;
    pd.colourCount = 1;
    pd.colourFormats[0] = rendvk::device()->swapchainFormat();
    pd.depthFormat = screen::depthFormat();
    gfx::DepthStencilState& ds = pd.depthStencil;
    // As D3D9's: no depth test also writes none, and a test that always passes and writes nothing
    // is no test.
    if (d.depthTest && (d.depthWrite || d.depthCompare != gfx::CompareOp::always))
    {
        ds.depthTest = true;
        ds.depthWrite = d.depthWrite;
        ds.depthCompare = d.depthCompare;
    }
    if (m.stencil != Stencil::off && hasStencil(pd.depthFormat))
    {
        ds.stencilTest = true;
        gfx::StencilFace face;
        if (m.stencil == Stencil::writeMask)
            face.pass = gfx::StencilOp::replace;  // compare always
        else
            face.compare = gfx::CompareOp::equal;
        ds.front = ds.back = face;
    }
    return pd;
}

// The D3D9 matrix `m` (or the identity) followed by the move from D3D9 clip space to Vulkan's: y
// points down, and D3D9's pixel centres lie half a pixel above and left of Vulkan's, so positions
// move half a pixel right and down in a viewport of `width` x `height` pixels.
void columns(const float* m, uint32_t width, uint32_t height, float out[4][4])
{
    static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (!m)
        m = identity;
    const float dx = width ? 1.0f / float(width) : 0.0f;
    const float dy = height ? 1.0f / float(height) : 0.0f;
    for (int row = 0; row < 4; ++row)
    {
        const float* r = m + row * 4;
        out[0][row] = r[0] + r[3] * dx;
        out[1][row] = -r[1] + r[3] * dy;
        out[2][row] = r[2];
        out[3][row] = r[3];
    }
}

uint32_t alphaTestBits(const Draw& d)
{
    if (!d.alphaTest || d.alphaCompare == gfx::CompareOp::always)
        return 0;
    return ((static_cast<uint32_t>(d.alphaCompare) + 1) << 8) | d.alphaRef;
}

// Sets the viewport and the scissor of the clip on `cmd`.
void applyClip(gfx::CommandList* cmd)
{
    int32_t x, y;
    uint32_t w, h;
    currentViewport(x, y, w, h);
    gfx::Viewport v;
    v.x = static_cast<float>(x);
    v.y = static_cast<float>(y);
    v.width = static_cast<float>(w);
    v.height = static_cast<float>(h);
    cmd->setViewport(v);
    uint32_t aw = 0, ah = 0;
    cmd->renderArea(aw, ah);
    gfx::Rect scissor{0, 0, aw, ah};
    if (g_clip.scissor)
        scissor = g_clip.scissorRect;
    cmd->setScissor(scissor);
}

} // namespace

gfx::BlendState alphaBlend()
{
    gfx::BlendState b;
    b.enable = true;
    b.srcColour = b.srcAlpha = gfx::BlendFactor::srcAlpha;
    b.dstColour = b.dstAlpha = gfx::BlendFactor::invSrcAlpha;
    return b;
}

uint32_t packColour(float r, float g, float b, float a)
{
    const auto byte = [](float v) -> uint32_t {
        if (!(v > 0.0f))  // NaN too
            return 0;
        return v >= 1.0f ? 255u : static_cast<uint32_t>(v * 255.0f + 0.5f);
    };
    return (byte(a) << 24) | (byte(r) << 16) | (byte(g) << 8) | byte(b);
}

bool draw(const Draw& d)
{
    if ((!d.vertices && !d.layeredVertices) || d.vertexCount == 0)
        return false;
    if (d.topology == gfx::Topology::pointList)
    {
        static bool logged = false;
        logOnce(logged, "point lists are not drawn");
        return false;
    }
    if (d.layer2 != Layer2::none && ((d.flags & kTexGen) || !(d.flags & kTexture)))
    {
        static bool logged = false;
        logOnce(logged, "a second layer needs kTexture and no kTexGen; not drawn");
        return false;
    }
    gfx::Device* device = rendvk::device();
    gfx::CommandList* cmd = device ? pass() : nullptr;
    if (!cmd)
        return false;
    const gfx::Pipeline pipeline = device->createPipeline(describe(d, g_clip.masking, d.topology));
    const uint64_t bytes = uint64_t(d.vertexCount) * sizeof(LayeredVertex);
    const gfx::TransientAllocation vertices = device->transient(bytes);
    if (!pipeline || !vertices)
        return false;  // logged by the graphics layer
    if (d.layeredVertices)
    {
        std::memcpy(vertices.data, d.layeredVertices, bytes);
    }
    else
    {
        LayeredVertex* out = static_cast<LayeredVertex*>(vertices.data);
        for (uint32_t i = 0; i < d.vertexCount; ++i)
        {
            std::memcpy(&out[i], &d.vertices[i], sizeof(Vertex));
            out[i].u2 = out[i].v2 = 0.0f;
        }
    }

    int32_t vx, vy;
    uint32_t vw, vh;
    currentViewport(vx, vy, vw, vh);
    Push push;
    columns(d.transform, vw, vh, push.column);
    std::memcpy(push.colour, d.colour, sizeof(push.colour));
    std::memcpy(push.texGenS, d.texGenS, sizeof(push.texGenS));
    if (d.flags & kTexGen)
        std::memcpy(push.texGenT, d.texGenT, sizeof(push.texGenT));
    else
        push.layer2 = Layer2Push{0, 0, 0.0f, 0};
    push.texture = 0;
    push.sampler = 0;
    if (d.flags & kTexture)
    {
        // Index 0, the opaque black placeholder, for a texture without a GPU copy.
        push.texture = device->descriptor(d.gpuTexture ? d.gpuTexture : bridge::texture(d.texture));
        push.sampler = device->sampler(d.sampler);
    }
    if (d.layer2 != Layer2::none)
    {
        push.layer2.texture =
            device->descriptor(d.gpuTexture2 ? d.gpuTexture2 : bridge::texture(d.texture2));
        push.layer2.combine = static_cast<uint32_t>(d.layer2);
        push.layer2.mix = d.layer2Mix;
        push.layer2.unused = 0;
    }
    push.flags = d.flags;
    push.alphaTest = alphaTestBits(d);

    applyClip(cmd);
    cmd->setPipeline(pipeline);
    cmd->setStencil(g_clip.masking.ref, 0xFF, 0xFF);
    cmd->setVertexBuffer(0, vertices.buffer, vertices.offset);
    cmd->pushConstants(&push, sizeof(push));
    cmd->draw(d.vertexCount);
    return true;
}

void setViewport(int32_t x, int32_t y, uint32_t width, uint32_t height)
{
    g_clip.x = x;
    g_clip.y = y;
    g_clip.width = width;
    g_clip.height = height;
}

void viewport(int32_t& x, int32_t& y, uint32_t& width, uint32_t& height)
{
    currentViewport(x, y, width, height);
}

void setScissor(const gfx::Rect* rect)
{
    g_clip.scissor = rect != nullptr;
    if (rect)
        g_clip.scissorRect = *rect;
}

void setStencil(Stencil stencil, uint8_t ref)
{
    g_clip.masking.stencil = stencil;
    g_clip.masking.ref = ref;
}

void setColourWrites(bool on)
{
    g_clip.masking.colourWrites = on;
}

Masking masking()
{
    return g_clip.masking;
}

void setMasking(const Masking& masking)
{
    g_clip.masking = masking;
}

void resetClip()
{
    g_clip = Clip();
}

void clear(const gfx::Rect* rects, uint32_t count, const gfx::Colour& colour)
{
    gfx::CommandList* cmd = rendvk::device() ? pass() : nullptr;
    if (!cmd || !count)
        return;
    int32_t vx, vy;
    uint32_t vw, vh;
    currentViewport(vx, vy, vw, vh);
    std::vector<gfx::Rect> cut;
    for (uint32_t i = 0; i < count; ++i)
    {
        const gfx::Rect& r = rects[i];
        const int32_t left = std::max(r.x, vx), top = std::max(r.y, vy);
        const int32_t right = std::min<int64_t>(int64_t(r.x) + r.width, int64_t(vx) + vw);
        const int32_t bottom = std::min<int64_t>(int64_t(r.y) + r.height, int64_t(vy) + vh);
        if (right > left && bottom > top)
            cut.push_back(gfx::Rect{left, top, uint32_t(right - left), uint32_t(bottom - top)});
    }
    if (cut.empty())
        return;
    gfx::ClearValues values;
    values.colour = true;
    values.colourValue = colour;
    cmd->clear(values, cut.data(), static_cast<uint32_t>(cut.size()));
}

void prepare()
{
    static bool done = false;
    gfx::Device* device = rendvk::device();
    if (done || !device)
        return;
    done = true;
    Draw d;
    d.blend = alphaBlend();
    const gfx::Topology topologies[] = {gfx::Topology::triangleList, gfx::Topology::triangleStrip,
                                        gfx::Topology::lineStrip};
    Masking masks[3];
    masks[1].stencil = Stencil::writeMask;  // Swiff's mask: stencil only
    masks[1].colourWrites = false;
    masks[2].stencil = Stencil::insideMask;
    for (gfx::Topology t : topologies)
        for (const Masking& m : masks)
            device->createPipeline(describe(d, m, t));
}

} // namespace draw2d
} // namespace rendvk

// Called by the screen once its device exists (Screen.cpp, open).
extern "C" void rendvk_prepare_pipelines()
{
    rendvk::draw2d::prepare();
    rendvk::scene::prepare();
}

// Called by the screen before it destroys its device (Screen.cpp, close).
extern "C" void rendvk_release_device_objects()
{
    rendvk::scene::release();
}
