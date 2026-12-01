// rend-rewrite M1.4: the 2D draw helper; see Draw2D.h.
#include "Draw2D.h"

#include "../D3D9Off/Bridge.h"
#include "../Scene/Scene.h"
#include "../Gfx/Device.h"

#include <cstdio>
#include <cstring>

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

// Logs `what` once.
void logOnce(bool& logged, const char* what)
{
    if (logged)
        return;
    logged = true;
    std::fprintf(stderr, "[rend-vk] draw2d: %s (logged once)\n", what);
    std::fflush(stderr);
}

gfx::PipelineDesc describe(const bridge::DrawState& state, gfx::Topology topology)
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
    pd.cull = state.cull;
    pd.frontFace = state.frontFace;
    pd.blend[0] = state.blend;
    pd.depthStencil = state.depthStencil;
    pd.colourCount = 1;
    pd.colourFormats[0] = state.colourFormat;
    pd.depthFormat = state.depthFormat;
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

uint32_t alphaTestBits(const bridge::DrawState& state)
{
    if (!state.alphaTest)
        return 0;
    return ((static_cast<uint32_t>(state.alphaCompare) + 1) << 8) | state.alphaRef;
}

} // namespace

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
    bridge::DrawState state;
    gfx::CommandList* cmd = bridge::pass(&state);
    gfx::Device* device = bridge::device();
    if (!cmd || !device)
        return false;
    const gfx::Pipeline pipeline = device->createPipeline(describe(state, d.topology));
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

    Push push;
    columns(d.transform, state.viewportWidth, state.viewportHeight, push.column);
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
    push.alphaTest = alphaTestBits(state);

    cmd->setPipeline(pipeline);
    cmd->setStencil(state.stencilRef, state.stencilReadMask, state.stencilWriteMask);
    cmd->setBlendConstants(state.blendConstant);
    cmd->setVertexBuffer(0, vertices.buffer, vertices.offset);
    cmd->pushConstants(&push, sizeof(push));
    cmd->draw(d.vertexCount);
    return true;
}

void prepare()
{
    static bool done = false;
    gfx::Format colour, depth;
    gfx::Device* device = bridge::device();
    if (done || !device || !bridge::backBufferFormats(colour, depth))
        return;
    done = true;

    bridge::DrawState state;
    state.colourFormat = colour;
    gfx::BlendState& b = state.blend;
    b.enable = true;
    b.srcColour = b.srcAlpha = gfx::BlendFactor::srcAlpha;
    b.dstColour = b.dstAlpha = gfx::BlendFactor::invSrcAlpha;

    gfx::DepthStencilState mask;  // Swiff's mask: stencil only, the reference replaces
    mask.stencilTest = true;
    mask.front.pass = mask.back.pass = gfx::StencilOp::replace;
    gfx::DepthStencilState inside;  // draws where the stencil equals the reference
    inside.stencilTest = true;
    inside.front.compare = inside.back.compare = gfx::CompareOp::equal;

    const gfx::Topology topologies[] = {gfx::Topology::triangleList, gfx::Topology::triangleStrip,
                                        gfx::Topology::lineStrip};
    const gfx::Format depths[] = {depth, gfx::Format::undefined};
    for (gfx::Format d : depths)
    {
        state.depthFormat = d;
        for (gfx::Topology t : topologies)
        {
            state.blend.writeMask = gfx::kWriteAll;
            state.depthStencil = gfx::DepthStencilState();
            device->createPipeline(describe(state, t));
            if (d != gfx::Format::d24UnormS8 && d != gfx::Format::d32FloatS8)
                continue;
            state.depthStencil = inside;
            device->createPipeline(describe(state, t));
            state.blend.writeMask = 0;
            state.depthStencil = mask;
            device->createPipeline(describe(state, t));
        }
        if (d == gfx::Format::undefined)
            break;
    }
}

} // namespace draw2d
} // namespace rendvk

// Called by the D3D9 stand-in once its device exists (D3D9Off.cpp, CreateDevice).
extern "C" void rendvk_prepare_pipelines()
{
    rendvk::draw2d::prepare();
    rendvk::scene::prepare();
}

// Called by the D3D9 stand-in when its device is destroyed, while the graphics device exists
// (D3D9Off.cpp, ~Device).
extern "C" void rendvk_release_device_objects()
{
    rendvk::scene::release();
}
