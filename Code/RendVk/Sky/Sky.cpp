// rend-rewrite M2.10, M3.4: the sky dome on the GPU; see Sky.h.
#include "Sky.h"

#include "../D3D9Off/Bridge.h"
#include "../Light/Light.h"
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
    float output[4];            // the factor on the output colour
    float previousToClip[4][4]; // the last frame's toClip without its jitter, for the motion (M6.4)
    float toWorld[4][4];        // columns of the dome-to-world matrix, around the viewer (M6.8)
    fog::gpu::FogFrame fog;     // the fog the dome takes above the horizon (M6.8); zeros for none
};
static_assert(sizeof(SkyRecord) == 320 + 64 + sizeof(fog::gpu::FogFrame), "SkyRecord matches sky.slang");

// Shaders/sky.slang, Push.
struct Push
{
    uint32_t tableBuffer;
    uint32_t recordOffset;
    uint32_t frameBuffer;  // the scene's frame constants (M6.4); 0 for a capture
    uint32_t frameOffset;
};

struct State
{
    bool prepared = false;
    gfx::Pipeline list;
    gfx::Pipeline strip;
    gfx::Pipeline captureList;   // the environment's capture: its format, no depth
    gfx::Pipeline captureStrip;
    uint32_t clampSampler = 0;
    float previousToClip[16] = {};  // the last scene frame's dome-to-clip matrix, unjittered (M6.4)
    bool hasPrevious = false;
    uint32_t wrapSampler = 0;
    Frame captured;  // the frame offered to the environment, valid until light::update has run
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

// Records the dome with `toClip` (a row-vector matrix into Vulkan clip space, y down) and the
// output factor `output`, in a pass open on `cmd` whose pipelines `list` and `strip` fit.
// `previousMatrix` is where the dome was the frame before (the motion, M6.4); for a capture
// (`capture`), `toClipMatrix` again.
void record(gfx::CommandList& cmd, const Frame& f, const float* toClipMatrix, const float* previousMatrix,
            float output, gfx::Pipeline list, gfx::Pipeline strip, bool capture)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const mesh::Geometry& g = *f.geometry;

    SkyRecord r{};
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
        {
            r.toClip[column][row] = toClipMatrix[row * 4 + column];
            r.previousToClip[column][row] = previousMatrix[row * 4 + column];
            r.toWorld[column][row] = f.domeToWorld[row * 4 + column];
        }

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
    r.output[0] = output;
    // The fog (M6.8): the scene's, in a band above the horizon, in the scene and the capture alike.
    if (f.mode != Mode::underWater)
        r.fog = scene::fog();

    const gfx::TransientAllocation table = device->transient(sizeof(r), 256);
    if (!table)
        return;  // logged by the graphics layer
    std::memcpy(table.data, &r, sizeof(r));

    const scene::FrameRef frame = capture ? scene::FrameRef() : scene::frame();
    Push push{device->descriptor(table.buffer), static_cast<uint32_t>(table.offset), frame.buffer, frame.offset};
    cmd.setPipeline(f.strip ? strip : list);
    cmd.setIndexBuffer(g.indices.buffer, g.indices.offset, gfx::IndexType::uint16);
    cmd.pushConstants(&push, sizeof(push));
    cmd.drawIndexed(f.indexCount, 1, 0, 0);
}

// light::DrawCapture: the offered frame into one face of the environment's capture, unexposed.
void drawCapture(gfx::CommandList& cmd, const float* worldToClip, void* user)
{
    const Frame& f = *static_cast<const Frame*>(user);
    State& s = state();
    float toClip[16];
    multiply(f.domeToWorld, worldToClip, toClip);
    toClip[15] = 1.0f;  // as in the scene (draw)
    record(cmd, f, toClip, toClip, 1.0f, s.captureList, s.captureStrip, true);
}

// What the dome draws, for the environment: its geometry, mode, textures and lighting blend.
uint64_t captureKey(const Frame& f)
{
    gfx::Device* const device = bridge::device();
    uint64_t h = 1469598103934665603ull;  // FNV-1a over the fields
    auto mix = [&h](uint64_t v) {
        for (int i = 0; i < 8; ++i)
        {
            h ^= (v >> (i * 8)) & 0xFFu;
            h *= 1099511628211ull;
        }
    };
    mix(reinterpret_cast<uintptr_t>(f.geometry));
    mix(static_cast<uint64_t>(f.mode));
    mix(device->descriptor(f.skyTexture));
    mix(device->descriptor(f.cloudTexture));
    mix(device->descriptor(f.cloudTexture2));
    uint32_t blend = 0;
    std::memcpy(&blend, &f.lightingBlend, sizeof(blend));
    mix(blend);
    // The fog the capture takes (M6.8): its colour and the sun's lobe.
    const fog::gpu::FogFrame& fog = scene::fog();
    const float fogValues[8] = {fog.colour.x, fog.colour.y, fog.colour.z, fog.medium.x,
                                fog.sun.x, fog.sun.y, fog.sun.z, fog.sun.w};
    for (float v : fogValues)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        mix(bits);
    }
    return h;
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

    // The dome to clip space: its view-space placement times the scene's projection, y flipped into
    // Vulkan's clip space. Element 15 is set to 1 after the multiplication, as retail sets it in its
    // world-view-projection matrix (the w the dome's translation would give is replaced).
    float toClip[16];
    multiply(f.domeToView, scene::view().projection, toClip);
    toClip[15] = 1.0f;
    for (int row = 0; row < 4; ++row)
        toClip[row * 4 + 1] = -toClip[row * 4 + 1];
    // The motion (M6.4): the last frame's matrix, or this one's after a cut; drawn with the jitter.
    if (!s.hasPrevious || !scene::hasPreviousFrame())
        std::memcpy(s.previousToClip, toClip, sizeof(toClip));
    float jittered[16];
    std::memcpy(jittered, toClip, sizeof(toClip));
    scene::applyJitter(jittered);
    const light::gpu::float4& exposure = scene::light().exposure;
    record(cmd, f, jittered, s.previousToClip, exposure.x * exposure.z, s.list, s.strip, false);
    std::memcpy(s.previousToClip, toClip, sizeof(toClip));
    s.hasPrevious = true;

    s.captured = f;
    light::CaptureSource source;
    source.key = captureKey(f);
    source.draw = drawCapture;
    source.user = &s.captured;
    light::offer(source);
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
    for (int i = 0; i < 4; ++i)
    {
        const bool capture = i >= 2;
        gfx::PipelineDesc pd;
        const bool strip = (i & 1) != 0;
        pd.name = capture ? (strip ? "sky capture strip" : "sky capture") : (strip ? "sky dome strip" : "sky dome");
        pd.module = "sky";
        pd.vertexEntry = "vsSky";
        pd.fragmentEntry = "psSky";
        pd.topology = strip ? gfx::Topology::triangleStrip : gfx::Topology::triangleList;
        pd.cull = gfx::CullMode::none;
        pd.colourCount = 1;
        if (capture)
        {
            // The environment's capture: no depth (Light/Light.h).
            pd.colourFormats[0] = light::kCaptureFormat;
            (strip ? s.captureStrip : s.captureList) = device->createPipeline(pd);
            continue;
        }
        pd.fragmentEntry = "psSkyScene";
        scene::describeTargets(pd, scene::kWritesMotion);
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = true;
        pd.depthStencil.depthWrite = false;
        pd.depthStencil.depthCompare = scene::kDepthCompare;
        (strip ? s.strip : s.list) = device->createPipeline(pd);
    }
}

} // namespace sky
} // namespace rendvk
