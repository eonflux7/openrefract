// rend-rewrite M2.10: the sky dome on the GPU; see Sky.h.
#include "Sky.h"

#include "../D3D9Off/Bridge.h"
#include "../Scene/Scene.h"

#include <cstdio>
#include <cstring>

namespace rendvk {
namespace sky {

namespace {

// One vertex element as the shader reads it: its address in the vertex buffer for vertex 0, the
// stride and the element type (gfx::VertexElement).
struct AttributeRecord
{
    uint32_t address;
    uint32_t stride;
    uint32_t type;
    uint32_t pad;
};

// The record Shaders/sky.slang reads; every field is a 16-byte row.
struct SkyRecord
{
    float toClip[4][4];         // columns of the dome-to-clip matrix
    float texOffset[4];         // the first layer's xy, the second's
    float clouds[4];            // fade start, fade span, the two layers' weights
    float lighting[4];          // the lit colour, the blend
    float fogColour[4];
    float scale[4];             // position x, y, z; texture coordinates
    uint32_t header[4];         // vertex buffer, mode, w of the dome's positions (float bits)
    AttributeRecord position;
    AttributeRecord texcoord0;
    AttributeRecord texcoord1;
    uint32_t textures[4];       // sky, cloud, cloud 2
    uint32_t samplers[4];       // clamp, wrap
};
static_assert(sizeof(SkyRecord) == 240, "SkyRecord matches sky.slang");

// Shaders/sky.slang, Push.
struct Push
{
    uint32_t tableBuffer;
    uint32_t recordOffset;
    uint32_t pad[2];
};

struct State
{
    bool prepared = false;
    gfx::Pipeline list;
    gfx::Pipeline strip;
    uint32_t clampSampler = 0;
    uint32_t wrapSampler = 0;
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
    std::fprintf(stderr, "[rend-vk] sky: %s (logged once)\n", what);
    std::fflush(stderr);
}

AttributeRecord attribute(const mesh::Geometry& g, mesh::Usage usage, uint8_t index)
{
    AttributeRecord a{0, 0, static_cast<uint32_t>(gfx::VertexElement::unused), 0};
    for (const mesh::Stream& s : g.streams)
    {
        if (!s.stride)
            continue;
        for (uint8_t e = 0; e < s.elementCount; ++e)
            if (s.elements[e].usage == usage && s.elements[e].index == index)
            {
                a.address = static_cast<uint32_t>(g.vertices.offset) + s.offset + s.elements[e].offset;
                a.stride = s.stride;
                a.type = static_cast<uint32_t>(s.elements[e].type);
                return a;
            }
    }
    return a;
}

// out = a * b, D3D9 row-vector matrices.
void multiply(const float* a, const float* b, float* out)
{
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
        {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += a[r * 4 + k] * b[k * 4 + c];
            out[r * 4 + c] = sum;
        }
}

} // namespace

void draw(gfx::CommandList& cmd, const Frame& f)
{
    State& s = state();
    if (!f.geometry || !f.geometry->vertices || !f.geometry->indices || f.indexCount == 0)
    {
        static bool logged = false;
        logOnce(logged, "the sky template has no geometry in the pool; the dome is not drawn");
        return;
    }
    gfx::Device* const device = bridge::device();
    if (!device || !s.prepared)
    {
        static bool logged = false;
        logOnce(logged, "no device or no pipelines; the dome is not drawn");
        return;
    }
    const mesh::Geometry& g = *f.geometry;

    SkyRecord r{};
    // The dome to clip space: its view-space placement times the scene's projection, y flipped into
    // Vulkan's clip space. Element 15 is set to 1 after the multiplication, as retail sets it in its
    // world-view-projection matrix (the w the dome's translation would give is replaced).
    float toClip[16];
    multiply(f.domeToView, scene::view().projection, toClip);
    toClip[15] = 1.0f;
    for (int row = 0; row < 4; ++row)
        toClip[row * 4 + 1] = -toClip[row * 4 + 1];
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
            r.toClip[column][row] = toClip[row * 4 + column];

    r.texOffset[0] = f.texOffset[0];
    r.texOffset[1] = f.texOffset[1];
    r.texOffset[2] = f.texOffset2[0];
    r.texOffset[3] = f.texOffset2[1];
    r.clouds[0] = f.cloudFade[0];
    r.clouds[1] = f.cloudFade[1];
    r.clouds[2] = f.cloudLerp[0];
    r.clouds[3] = f.cloudLerp[1];
    std::memcpy(r.lighting, f.lightingColour, sizeof(f.lightingColour));
    r.lighting[3] = f.lightingBlend;
    std::memcpy(r.fogColour, f.fogColour, sizeof(f.fogColour));
    r.fogColour[3] = 1.0f;
    std::memcpy(r.scale, g.positionScale, sizeof(g.positionScale));
    r.scale[3] = g.texcoordScale;

    // The no-cloud technique's vertex shader places the dome with w = 10 (vsSkyDomeNoClouds), the
    // others with w = 1.
    const float w = f.mode == Mode::noClouds ? 10.0f : 1.0f;
    r.header[0] = g.vertices.descriptor;
    r.header[1] = static_cast<uint32_t>(f.mode);
    std::memcpy(&r.header[2], &w, sizeof(w));
    r.position = attribute(g, mesh::Usage::position, 0);
    r.texcoord0 = attribute(g, mesh::Usage::texcoord, 0);
    r.texcoord1 = attribute(g, mesh::Usage::texcoord, 1);
    if (f.mode != Mode::noClouds && r.texcoord1.stride == 0)
    {
        static bool logged = false;
        logOnce(logged, "the sky template has no second texture coordinate set; the clouds use the first");
        r.texcoord1 = r.texcoord0;
    }
    r.textures[0] = device->descriptor(f.skyTexture);
    r.textures[1] = device->descriptor(f.cloudTexture);
    r.textures[2] = device->descriptor(f.cloudTexture2);
    r.samplers[0] = s.clampSampler;
    r.samplers[1] = s.wrapSampler;

    const gfx::TransientAllocation table = device->transient(sizeof(r), 256);
    if (!table)
        return;  // logged by the graphics layer
    std::memcpy(table.data, &r, sizeof(r));

    Push push{device->descriptor(table.buffer), static_cast<uint32_t>(table.offset), {0, 0}};
    cmd.setPipeline(f.strip ? s.strip : s.list);
    cmd.setIndexBuffer(g.indices.buffer, g.indices.offset, gfx::IndexType::uint16);
    cmd.pushConstants(&push, sizeof(push));
    cmd.drawIndexed(f.indexCount, 1, 0, 0);
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.prepared || !device)
        return;
    s.prepared = true;
    gfx::SamplerDesc clamp;  // the sky texture: retail's samplerClamp
    clamp.addressU = clamp.addressV = clamp.addressW = gfx::AddressMode::clamp;
    s.clampSampler = device->sampler(clamp);
    gfx::SamplerDesc wrap;   // the cloud layers: samplerWrap1, samplerWrap2
    s.wrapSampler = device->sampler(wrap);
    // Both faces: the camera is inside the dome. Depth is tested against the far plane and not
    // written (Sky.h).
    for (int i = 0; i < 2; ++i)
    {
        gfx::PipelineDesc pd;
        pd.name = i == 0 ? "sky dome" : "sky dome strip";
        pd.module = "sky";
        pd.vertexEntry = "vsSky";
        pd.fragmentEntry = "psSky";
        pd.topology = i == 0 ? gfx::Topology::triangleList : gfx::Topology::triangleStrip;
        pd.cull = gfx::CullMode::none;
        pd.colourCount = 1;
        pd.colourFormats[0] = scene::kColourFormat;
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = true;
        pd.depthStencil.depthWrite = false;
        pd.depthStencil.depthCompare = scene::kDepthCompare;
        (i == 0 ? s.list : s.strip) = device->createPipeline(pd);
    }
}

} // namespace sky
} // namespace rendvk
