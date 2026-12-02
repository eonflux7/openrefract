// rend-rewrite M3.4: the environment and exposure; see Light.h. Shaders/environment.slang.
#include "Light.h"

#include "Check.h"

#include "../D3D9Off/Bridge.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace rendvk {
namespace light {

namespace {

// The prefiltered cube: mip m holds perceptual roughness m / (kSpecularMips - 1), down to 4x4.
constexpr uint32_t kSpecularSize = 128;
constexpr uint32_t kSpecularMips = 6;
// The SH projection reads this mip of the captured cube (16x16 faces).
constexpr uint32_t kShMip = 3;
constexpr uint32_t kPrefilterSamples = 96;
constexpr uint32_t kDfgSize = 64;
constexpr uint32_t kDfgSamples = 1024;

// Shaders/environment.slang, Push.
struct Push
{
    uint32_t source;
    uint32_t sampler;
    uint32_t face;
    uint32_t mode;
    float roughness;
    float sourceSize;
    uint32_t sampleCount;
    float sourceMips;
    float value[4];
    float value2[4];
    float invSize[2];
    float shMip;
    float pad;
};
static_assert(sizeof(Push) == 80, "Push matches environment.slang");

struct State
{
    bool prepared = false;
    gfx::Texture capture;   // the source's sky, every level drawn by the source
    gfx::Texture specular;  // prefiltered
    gfx::Texture sh;        // 9x1, RGBA32F
    gfx::Texture dfg;       // kDfgSize squared, RG16F
    gfx::Buffer shReadback; // the SH coefficients of the last capture, for skyUp()
    gfx::Pipeline prefilter;
    gfx::Pipeline project;
    gfx::Pipeline dfgPipeline;
    uint32_t sampler = 0;
    bool ready = false;
    bool hasCapture = false;  // `captured` names the last capture's key
    uint64_t captured = 0;
    bool offered = false;
    CaptureSource offer;
    // update() calls left until the GPU has finished the first capture's SH copy (0: none pending).
    uint32_t shPending = 0;
    float skyUp = 0.0f;  // skyUp(): 0 until the first capture's coefficients have been read
};

// The frames a copy recorded in update() can still be in flight (Device.h: two), plus the frame
// recording it.
constexpr uint32_t kShReadbackDelay = 3;

// The luminance of the irradiance over pi at the normal straight up (+y) from the nine RGBA32F SH
// coefficients, as Shaders/lighting.slang's environmentIrradiance evaluates it: at +y only the basis
// functions 0, 1, 6 and 8 are not zero.
float upwardLuminance(const float* coefficients)
{
    const float weight[9] = {0.282095f, 0.488603f * (2.0f / 3.0f), 0.0f, 0.0f, 0.0f, 0.0f,
                             -0.315392f * 0.25f, 0.0f, -0.546274f * 0.25f};
    float rgb[3] = {0.0f, 0.0f, 0.0f};
    for (int i = 0; i < 9; ++i)
        for (int c = 0; c < 3; ++c)
            rgb[c] += coefficients[i * 4 + c] * weight[i];
    for (float& c : rgb)
        c = c > 0.0f ? c : 0.0f;
    return 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
}

State& state()
{
    static State s;
    return s;
}

void log(const char* what)
{
    std::fprintf(stderr, "[rend-vk] light: %s\n", what);
    std::fflush(stderr);
}

// Vulkan's cube faces (+x, -x, +y, -y, +z, -z): the face's forward axis, the axis along which u
// grows and the one along which v grows (down the face). Shaders/environment.slang, cubeDirection.
const float kFaceAxes[6][3][3] = {
    {{1, 0, 0}, {0, 0, -1}, {0, -1, 0}},
    {{-1, 0, 0}, {0, 0, 1}, {0, -1, 0}},
    {{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},
    {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}},
    {{0, 0, 1}, {1, 0, 0}, {0, -1, 0}},
    {{0, 0, -1}, {-1, 0, 0}, {0, -1, 0}},
};

// The world-to-clip matrix of a face: clip x = p . u, y = p . v, w = p . forward (a 90-degree
// frustum), z = 0. Row-vector convention: element [row * 4 + column], clip = p * M.
void faceMatrix(uint32_t face, float out[16])
{
    std::memset(out, 0, 16 * sizeof(float));
    const float(*axes)[3] = kFaceAxes[face];
    for (int i = 0; i < 3; ++i)
    {
        out[i * 4 + 0] = axes[1][i];
        out[i * 4 + 1] = axes[2][i];
        out[i * 4 + 3] = axes[0][i];
    }
}

gfx::Pipeline fullscreen(gfx::Device& device, const char* name, const char* entry, gfx::Format format)
{
    gfx::PipelineDesc pd;
    pd.name = name;
    pd.module = "environment";
    pd.vertexEntry = "fullscreenVs";
    pd.fragmentEntry = entry;
    pd.colourCount = 1;
    pd.colourFormats[0] = format;
    return device.createPipeline(pd);
}

// Draws a full-screen pass into one mip level and face of `target`.
bool drawInto(gfx::CommandList& cmd, gfx::Texture target, uint32_t mip, uint32_t layer, gfx::Pipeline pipeline,
              Push push, uint32_t width, uint32_t height, const char* name)
{
    gfx::PassDesc pass;
    pass.name = name;
    pass.colourCount = 1;
    pass.colour[0].texture = target;
    pass.colour[0].mip = mip;
    pass.colour[0].layer = layer;
    pass.colour[0].load = gfx::LoadOp::discard;
    if (!cmd.beginPass(pass))
    {
        cmd.endPass();
        return false;
    }
    push.invSize[0] = 1.0f / float(width);
    push.invSize[1] = 1.0f / float(height);
    cmd.setPipeline(pipeline);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(3);
    cmd.endPass();
    return true;
}

bool makeDfg(gfx::Device& device)
{
    State& s = state();
    gfx::CommandList* const cmd = device.beginFrame();
    if (!cmd)
        return false;
    gfx::PassDesc pass;
    pass.name = "light: DFG table";
    pass.colourCount = 1;
    pass.colour[0].texture = s.dfg;
    pass.colour[0].load = gfx::LoadOp::discard;
    if (!cmd->beginPass(pass))
    {
        cmd->endPass();
        return false;
    }
    Push push{};
    push.sampleCount = kDfgSamples;
    push.invSize[0] = push.invSize[1] = 1.0f / float(kDfgSize);
    cmd->setPipeline(s.dfgPipeline);
    cmd->pushConstants(&push, sizeof(push));
    cmd->draw(3);
    cmd->endPass();
    return device.finish();
}

} // namespace

gfx::Texture dfgTable()
{
    return state().dfg;
}

float exposureFromEv100(float ev100)
{
    return 1.0f / (1.2f * std::exp2(ev100));
}

void offer(const CaptureSource& source)
{
    State& s = state();
    s.offer = source;
    s.offered = source.draw != nullptr;
}

bool filter(gfx::CommandList& cmd, gfx::Texture source)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.prepared || !device)
        return false;
    const uint32_t sourceIndex = device->descriptor(source);
    bool ok = true;
    for (uint32_t mip = 0; mip < kSpecularMips; ++mip)
        for (uint32_t face = 0; face < 6; ++face)
        {
            Push push{};
            push.source = sourceIndex;
            push.sampler = s.sampler;
            push.face = face;
            push.roughness = float(mip) / float(kSpecularMips - 1);
            push.sourceSize = float(kCaptureSize);
            push.sampleCount = mip == 0 ? 1 : kPrefilterSamples;
            push.sourceMips = float(kCaptureMips);
            ok = drawInto(cmd, s.specular, mip, face, s.prefilter, push, kSpecularSize >> mip,
                          kSpecularSize >> mip, "light: prefilter") && ok;
        }
    Push push{};
    push.source = sourceIndex;
    push.sampler = s.sampler;
    push.sourceSize = float(kCaptureSize);
    push.sourceMips = float(kCaptureMips);
    push.shMip = float(kShMip);
    ok = drawInto(cmd, s.sh, 0, 0, s.project, push, 9, 1, "light: SH projection") && ok;
    s.ready = ok;
    return ok;
}

void update(gfx::CommandList& cmd)
{
    State& s = state();
    if (s.shPending && --s.shPending == 0)
    {
        gfx::Device* const device = bridge::device();
        if (const void* mapped = device ? device->mapped(s.shReadback) : nullptr)
        {
            float coefficients[9 * 4];
            std::memcpy(coefficients, mapped, sizeof(coefficients));
            s.skyUp = upwardLuminance(coefficients);
            std::fprintf(stderr, "[rend-vk] light: environment read: %.4f units straight up (irradiance over pi)\n",
                         s.skyUp);
            std::fflush(stderr);
        }
    }
    const bool offered = s.offered;
    s.offered = false;
    if (!offered || !s.prepared || (s.hasCapture && s.captured == s.offer.key))
        return;
    s.hasCapture = true;
    s.captured = s.offer.key;
    bool ok = true;
    for (uint32_t mip = 0; mip < kCaptureMips && ok; ++mip)
        for (uint32_t face = 0; face < 6 && ok; ++face)
        {
            gfx::PassDesc pass;
            pass.name = "light: capture";
            pass.colourCount = 1;
            pass.colour[0].texture = s.capture;
            pass.colour[0].mip = mip;
            pass.colour[0].layer = face;
            pass.colour[0].load = gfx::LoadOp::clear;  // black where the source draws nothing
            if (!cmd.beginPass(pass))
            {
                cmd.endPass();
                ok = false;
                break;
            }
            float m[16];
            faceMatrix(face, m);
            s.offer.draw(cmd, m, s.offer.user);
            cmd.endPass();
        }
    ok = ok && filter(cmd, s.capture);
    s.ready = ok;
    // Only the first capture after invalidate() is read back: later ones (the dome under water, the
    // fog it takes) must not move the light that skyUp() sets.
    if (ok && s.skyUp == 0.0f && !s.shPending && s.shReadback && cmd.copyToBuffer(s.sh, 0, 0, s.shReadback))
        s.shPending = kShReadbackDelay;
    std::fprintf(stderr, "[rend-vk] light: environment %s (source %016llx)\n",
                 ok ? "captured and filtered" : "capture FAILED; no ambient light",
                 static_cast<unsigned long long>(s.offer.key));
    std::fflush(stderr);
}

void invalidate()
{
    State& s = state();
    s.ready = false;
    s.hasCapture = false;
    s.shPending = 0;
    s.skyUp = 0.0f;
}

float skyUp()
{
    return state().skyUp;
}

void describe(gpu::LightFrame& frame)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const bool ready = s.ready && device;
    frame.environment.x = ready ? device->descriptor(s.specular) : 0;
    frame.environment.y = kSpecularMips;
    frame.environment.z = ready ? device->descriptor(s.sh) : 0;
    frame.environment.w = device ? device->descriptor(s.dfg) : 0;
    frame.params.x = s.sampler;
    frame.params.y = ready ? gpu::kEnvironmentReady : gpu::kEnvironmentNone;
    frame.params.z = frame.params.w = 0;
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.prepared || !device)
        return;

    gfx::SamplerDesc linear;
    linear.addressU = linear.addressV = linear.addressW = gfx::AddressMode::clamp;
    s.sampler = device->sampler(linear);

    gfx::TextureDesc cube;
    cube.type = gfx::TextureType::cube;
    cube.format = kCaptureFormat;
    cube.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::colorTarget | gfx::TextureUsage::copySource;
    cube.layers = 6;
    cube.width = cube.height = kCaptureSize;
    cube.mipLevels = kCaptureMips;
    cube.name = "light: capture";
    s.capture = device->createTexture(cube);
    cube.width = cube.height = kSpecularSize;
    cube.mipLevels = kSpecularMips;
    cube.name = "light: specular";
    s.specular = device->createTexture(cube);

    gfx::TextureDesc sh;
    sh.format = gfx::Format::rgba32Float;
    sh.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::colorTarget | gfx::TextureUsage::copySource;
    sh.width = 9;
    sh.name = "light: SH";
    s.sh = device->createTexture(sh);
    gfx::TextureDesc dfg = sh;
    dfg.format = gfx::Format::rg16Float;
    dfg.width = dfg.height = kDfgSize;
    dfg.name = "light: DFG";
    s.dfg = device->createTexture(dfg);
    gfx::BufferDesc readback;
    readback.size = 9 * 4 * sizeof(float);
    readback.memory = gfx::Memory::readback;
    readback.name = "light: SH readback";
    s.shReadback = device->createBuffer(readback);

    s.prefilter = fullscreen(*device, "light: prefilter", "prefilterPs", kCaptureFormat);
    s.project = fullscreen(*device, "light: SH projection", "shPs", gfx::Format::rgba32Float);
    s.dfgPipeline = fullscreen(*device, "light: DFG table", "dfgPs", gfx::Format::rg16Float);

    if (!s.capture || !s.specular || !s.sh || !s.dfg || !s.shReadback || !s.prefilter || !s.project || !s.dfgPipeline ||
        !makeDfg(*device))
    {
        log("the environment could not be made; nothing has ambient light");
        return;
    }
    s.prepared = true;
    runCheck();
    invalidate();
}

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (device)
        for (gfx::Texture t : {s.capture, s.specular, s.sh, s.dfg})
            if (t)
                device->destroy(t);
    if (device && s.shReadback)
        device->destroy(s.shReadback);
    s = State();  // the pipelines and the sampler go with the device
}

} // namespace light
} // namespace rendvk
