// rend-rewrite M5.11: water; see Water.h.
#include "Water.h"

#include "../D3D9Off/Bridge.h"
#include "../GpuScene/GpuScene.h"
#include "../Heightfield/Heightfield.h"
#include "../Particle/Particle.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rendvk {
namespace water {

// Sizes in ratios that do not tile together (about 6.9 and 6.3), so no pattern repeats at a scale
// the next cascade could show.
const float kCascadeSize[gpu::kWaterCascades] = {257.0f, 37.3f, 5.9f};

namespace {

constexpr uint32_t kGrid = 128;
constexpr uint32_t kMips = 8;  // 128 down to 1
constexpr uint32_t kFields = 3;
constexpr uint32_t kSeaSegments = 64;
constexpr float kPi = 3.14159265358979f;
constexpr float kGravity = 9.81f;
// The waves repeat after this many seconds: each frequency is rounded to whole turns over it.
constexpr float kLoopSeconds = 1024.0f;
// Each cascade's band ends where the next one's waves are six of its fundamental's wavelength
// long: a cascade leaves its shortest waves, the least resolved, to the next.
constexpr float kBandFundamentals = 6.0f;
// The spectrum's small-wave cutoff (exp(-(k l)^2), metres): ripples shorter than about a centimetre.
constexpr float kSmallWaves = 0.002f;
// The share of the spectrum's energy travelling against the wind.
constexpr float kAgainstWind = 0.25f;
// Foam where the displaced surface's Jacobian drops below this, full over the range below it.
constexpr float kFoamJacobian = 0.6f;
constexpr float kFoamRange = 0.5f;

// Shaders/watersim.slang, SimPush.
struct SimPush
{
    uint32_t spectrum;
    uint32_t scratch;
    uint32_t cascade;
    uint32_t target;
    float size[4];
    float params[4];
    uint32_t mips[8];
};
static_assert(sizeof(SimPush) == 80, "SimPush matches watersim.slang");

// Shaders/waterscene.slang, SeaPush.
struct SeaPush
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t materialBuffer;
    uint32_t material;
    float height;
    uint32_t segments;
    uint32_t pad[2];
};
static_assert(sizeof(SeaPush) == 32, "SeaPush matches waterscene.slang");

struct Body
{
    float height = 0.0f;
    uint32_t generation = 1;
    bool live = false;
};

struct State
{
    Settings settings;
    bool spectrumDirty = true;
    float unresolvedSlope = 0.0f;  // the mean square slope no cascade resolves
    float resolvedSlope = 0.0f;    // and the one they do, for the log

    bool seaOn = false;
    float seaHeight = 0.0f;
    material::Instance seaInstance;
    std::vector<Body> bodies;
    std::vector<uint32_t> freeBodies;
    uint32_t liveBodies = 0;
    SunMap sunMap;

    double time = 0.0;
    bool timeHeld = false;

    gfx::Texture cascades[gpu::kWaterCascades];
    gfx::Buffer spectrum;
    gfx::Buffer scratch;
    bool simulated = false;  // the cascades hold waves
    gfx::Pipeline rows, columns, mips;
    gfx::Pipeline sea, seaDepth;
    uint32_t sampler = 0;
    uint32_t clampSampler = 0;

    bool drawing = false;  // update() decided this frame draws water
    bool seaDrawn = false;
    uint32_t simulations = 0;
};

State& state()
{
    static State s;
    return s;
}

void logf(const char* format, ...)
{
    std::fputs("[rend-vk] water: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

// The heights particles pass through: the sea's and every body's, each once.
void publishHeights()
{
    State& s = state();
    std::vector<float> heights;
    auto add = [&heights](float h) {
        for (float known : heights)
            if (std::fabs(known - h) < 0.01f)
                return;
        heights.push_back(h);
    };
    if (s.seaOn)
        add(s.seaHeight);
    for (const Body& b : s.bodies)
        if (b.live)
            add(b.height);
    particle::setPassThroughHeights(heights.data(), static_cast<uint32_t>(heights.size()));
}

// A deterministic generator for the spectrum's amplitudes: the same waves every load.
struct Random
{
    uint64_t state;
    explicit Random(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1) {}
    double uniform()
    {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return double((state * 0x2545F4914F6CDD1Dull) >> 11) * (1.0 / 9007199254740992.0);
    }
    // Two independent standard normal values (Box and Muller).
    void normals(double& a, double& b)
    {
        const double u = std::max(uniform(), 1e-12);
        const double v = uniform();
        const double r = std::sqrt(-2.0 * std::log(u));
        a = r * std::cos(2.0 * kPi * v);
        b = r * std::sin(2.0 * kPi * v);
    }
};

// The directional spreading: cos^2 of the angle to the wind, kAgainstWind of it against the wind.
double spreading(double cosine)
{
    return cosine * cosine * (cosine < 0.0 ? kAgainstWind : 1.0);
}

// The Phillips spectrum's shape at wave number k (rad/m) without its amplitude and direction.
double phillips(double k, double windLength)
{
    if (k <= 0.0)
        return 0.0;
    const double kl = k * windLength;
    return std::exp(-1.0 / (kl * kl)) / (k * k * k * k) * std::exp(-(k * kSmallWaves) * (k * kSmallWaves));
}

// The band of wave numbers cascade c simulates.
void band(uint32_t c, double& low, double& high)
{
    low = c == 0 ? 0.0 : kBandFundamentals * 2.0 * kPi / kCascadeSize[c];
    high = c + 1 < gpu::kWaterCascades ? kBandFundamentals * 2.0 * kPi / kCascadeSize[c + 1] : 1e30;
}

// The initial spectrum of every cascade (a float2 per mode), scaled so that the waves' mean square
// slope is Cox and Munk's for the wind's speed (0.003 + 0.00512 U, a clean sea), and the share of it
// the cascades cannot resolve.
std::vector<float> makeSpectrum()
{
    State& s = state();
    const Settings& w = s.settings;
    const double speed = std::max(double(w.windSpeed), 0.5);
    const double windLength = speed * speed / kGravity;
    const double direction = w.windDirection * kPi / 180.0;
    const double wx = std::cos(direction), wz = std::sin(direction);

    // The amplitude: the integral of k^2 P(k) over the plane, in polar form (the radial part on a
    // logarithmic grid: k^2 P k dk = shape(k) k^4 d(ln k)).
    double radial = 0.0;
    const double lnLow = std::log(1e-4), lnHigh = std::log(1e4);
    const int steps = 8000;
    for (int i = 0; i < steps; ++i)
    {
        const double k = std::exp(lnLow + (lnHigh - lnLow) * (i + 0.5) / steps);
        radial += phillips(k, windLength) * k * k * k * k * (lnHigh - lnLow) / steps;
    }
    const double angular = kPi / 2.0 * (1.0 + kAgainstWind);
    const double target = 0.003 + 0.00512 * speed;
    const double amplitude = target / (angular * radial);

    std::vector<float> h0(size_t(gpu::kWaterCascades) * kGrid * kGrid * 2, 0.0f);
    double resolved = 0.0;
    Random random(12345);
    for (uint32_t c = 0; c < gpu::kWaterCascades; ++c)
    {
        double low, high;
        band(c, low, high);
        const double dk = 2.0 * kPi / kCascadeSize[c];
        for (uint32_t j = 0; j < kGrid; ++j)
            for (uint32_t i = 0; i < kGrid; ++i)
            {
                double a, b;
                random.normals(a, b);  // drawn for every mode, so a band change keeps the others
                if (i == 0 || j == 0)
                    continue;  // the Nyquist modes, whose opposites the grid does not hold
                const double kx = dk * (double(i) - kGrid / 2), kz = dk * (double(j) - kGrid / 2);
                const double k = std::sqrt(kx * kx + kz * kz);
                if (k <= 0.0 || k < low || k >= high)
                    continue;
                const double p = amplitude * phillips(k, windLength) * spreading((kx * wx + kz * wz) / k);
                resolved += k * k * p * dk * dk;
                const double scale = std::sqrt(p) * dk * 0.5;
                const size_t at = ((size_t(c) * kGrid + j) * kGrid + i) * 2;
                h0[at] = float(a * scale);
                h0[at + 1] = float(b * scale);
            }
    }
    s.resolvedSlope = float(resolved);
    s.unresolvedSlope = float(std::max(target - resolved, 0.0));
    logf("spectrum: wind %.1f m/s towards %.0f degrees, mean square slope %.4f (%.4f resolved by cascades of %.0f, "
         "%.1f and %.1f m)",
         speed, double(w.windDirection), target, resolved, double(kCascadeSize[0]), double(kCascadeSize[1]),
         double(kCascadeSize[2]));
    return h0;
}

// Makes the simulation's buffers and textures; false while the device or a resource is missing.
bool prepareResources(gfx::Device& device)
{
    State& s = state();
    if (s.spectrum && s.scratch && s.cascades[0])
        return true;
    gfx::BufferDesc bd;
    bd.usage = gfx::BufferUsage::storage;
    bd.memory = gfx::Memory::gpu;
    bd.size = uint64_t(gpu::kWaterCascades) * kGrid * kGrid * 8;
    bd.name = "water spectrum";
    s.spectrum = device.createBuffer(bd);
    bd.size = uint64_t(gpu::kWaterCascades) * kFields * kGrid * kGrid * 8;
    bd.name = "water scratch";
    s.scratch = device.createBuffer(bd);
    for (uint32_t c = 0; c < gpu::kWaterCascades; ++c)
    {
        gfx::TextureDesc td;
        td.format = gfx::Format::rgba16Float;
        td.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::storage;
        td.width = td.height = kGrid;
        td.mipLevels = kMips;
        td.name = "water cascade";
        s.cascades[c] = device.createTexture(td);
    }
    if (!s.spectrum || !s.scratch || !s.cascades[0] || !s.cascades[1] || !s.cascades[2])
        return false;  // logged by the graphics layer
    s.spectrumDirty = true;
    s.simulated = false;
    gfx::SamplerDesc wrap;
    wrap.maxAnisotropy = 8;
    s.sampler = device.sampler(wrap);
    gfx::SamplerDesc clamp;
    clamp.addressU = clamp.addressV = clamp.addressW = gfx::AddressMode::clamp;
    s.clampSampler = device.sampler(clamp);
    // The spectrum, the scratch and the textures with their mips (RGBA16F).
    const uint64_t bytes = uint64_t(gpu::kWaterCascades) * kGrid * kGrid * 8 * (1 + kFields) +
                           uint64_t(gpu::kWaterCascades) * kGrid * kGrid * 8 * 4 / 3;
    logf("simulation: %u cascades of %ux%u, %.2f MB", gpu::kWaterCascades, kGrid, kGrid, double(bytes) / (1 << 20));
    return true;
}

// The frame's waves: the spectrum at the water's time into every cascade's texture.
void simulate(gfx::CommandList& cmd, gfx::Device& device)
{
    State& s = state();
    if (!s.rows || !s.columns || !s.mips || !prepareResources(device))
        return;
    if (s.spectrumDirty)
    {
        const std::vector<float> h0 = makeSpectrum();
        device.upload(s.spectrum, 0, h0.data(), h0.size() * sizeof(float));
        s.spectrumDirty = false;
    }
    SimPush p{};
    p.spectrum = device.descriptor(s.spectrum);
    p.scratch = device.descriptor(s.scratch);
    for (uint32_t c = 0; c < gpu::kWaterCascades; ++c)
        p.size[c] = kCascadeSize[c];
    p.size[3] = float(s.time);
    p.params[0] = s.settings.choppiness;
    p.params[1] = kFoamJacobian;
    p.params[2] = kFoamRange;
    p.params[3] = kLoopSeconds;
    cmd.dispatch(s.rows, &p, sizeof(p), kGrid, gpu::kWaterCascades, 1, "water rows");
    // Each cascade's texture in a dispatch of its own: storage textures are written through indices
    // uniform over a dispatch.
    for (uint32_t c = 0; c < gpu::kWaterCascades; ++c)
    {
        p.cascade = c;
        p.target = device.storageDescriptor(s.cascades[c], 0);
        cmd.dispatch(s.columns, &p, sizeof(p), kGrid, 1, 1, "water columns");
    }
    for (uint32_t c = 0; c < gpu::kWaterCascades; ++c)
    {
        p.cascade = c;
        for (uint32_t m = 0; m < kMips; ++m)
            p.mips[m] = device.storageDescriptor(s.cascades[c], m);
        cmd.dispatch(s.mips, &p, sizeof(p), 1, 1, 1, "water mips");
    }
    s.simulated = true;
    ++s.simulations;
}

} // namespace

const Settings& settings()
{
    return state().settings;
}

void set(const Settings& settings)
{
    State& s = state();
    if (settings.windSpeed != s.settings.windSpeed || settings.windDirection != s.settings.windDirection)
        s.spectrumDirty = true;
    s.settings = settings;
}

material::ModelId model()
{
    static material::ModelId id = material::kNoModel;
    if (id == material::kNoModel)
    {
        material::ModelDesc d;
        d.name = "water surface";
        d.blockBytes = sizeof(gpu::WaterSurface);
        id = material::registerModel(d);
    }
    return id;
}

gpu::WaterSurface block(const Desc& d)
{
    gpu::WaterSurface b{};
    b.absorption = {d.absorption[0], d.absorption[1], d.absorption[2], d.roughness};
    b.scattering = {d.scattering[0], d.scattering[1], d.scattering[2], 0.0f};
    b.waves = {d.waves[0], d.waves[1], d.waves[2], d.foamStrength};
    b.shore = {d.shoreFade, d.shoreFoamDepth, d.shoreFoam, 0.0f};
    b.foam = {d.foamColour[0], d.foamColour[1], d.foamColour[2], d.foamRoughness};
    return b;
}

material::Instance create(const Desc& d)
{
    const gpu::WaterSurface b = block(d);
    return material::create(model(), d.state, &b, sizeof(b), d.name);
}

bool update(material::Instance instance, const Desc& d)
{
    const gpu::WaterSurface b = block(d);
    return material::update(instance, &b, sizeof(b));
}

void weightsForSize(float size, float out[gpu::kWaterCascades])
{
    for (uint32_t c = 0; c < gpu::kWaterCascades; ++c)
    {
        if (size <= 0.0f)
        {
            out[c] = 1.0f;
            continue;
        }
        const float ratio = size / kCascadeSize[c];  // 2 or more: full; 1 or less: none
        out[c] = std::min(std::max(ratio - 1.0f, 0.0f), 1.0f);
    }
}

void setSea(bool on, float height, material::Instance instance)
{
    State& s = state();
    const bool changed = on != s.seaOn || (on && height != s.seaHeight);
    s.seaOn = on && static_cast<bool>(instance);
    s.seaHeight = height;
    s.seaInstance = instance;
    if (changed)
    {
        logf(s.seaOn ? "sea at %.2f m" : "no sea", double(height));
        publishHeights();
    }
}

BodyId addBody(float height)
{
    State& s = state();
    uint32_t index;
    if (!s.freeBodies.empty())
    {
        index = s.freeBodies.back();
        s.freeBodies.pop_back();
    }
    else
    {
        index = static_cast<uint32_t>(s.bodies.size());
        s.bodies.emplace_back();
    }
    Body& b = s.bodies[index];
    b.live = true;
    b.height = height;
    ++s.liveBodies;
    publishHeights();
    BodyId id;
    id.index = index;
    id.generation = b.generation;
    return id;
}

void setBodyHeight(BodyId body, float height)
{
    State& s = state();
    if (!body || body.index >= s.bodies.size() || s.bodies[body.index].generation != body.generation ||
        !s.bodies[body.index].live || s.bodies[body.index].height == height)
        return;
    s.bodies[body.index].height = height;
    publishHeights();
}

void removeBody(BodyId body)
{
    State& s = state();
    if (!body || body.index >= s.bodies.size() || s.bodies[body.index].generation != body.generation ||
        !s.bodies[body.index].live)
        return;
    Body& b = s.bodies[body.index];
    b.live = false;
    ++b.generation;
    s.freeBodies.push_back(body.index);
    --s.liveBodies;
    publishHeights();
}

void setSunMap(const SunMap& map)
{
    state().sunMap = map;
}

void advance(float seconds)
{
    State& s = state();
    static bool checked = false;
    if (!checked)
    {
        checked = true;
        if (const char* held = std::getenv("BF2_REND_VK_WIND_TIME"))
        {
            s.timeHeld = true;
            s.time = std::fmod(std::max(std::atof(held), 0.0), double(kLoopSeconds));
            logf("time held at %.1f s (BF2_REND_VK_WIND_TIME)", s.time);
        }
    }
    if (!s.timeHeld && seconds > 0.0f)
        s.time = std::fmod(s.time + seconds, double(kLoopSeconds));
}

void update(gfx::CommandList& cmd, const scene::View& view)
{
    State& s = state();
    s.drawing = false;
    s.seaDrawn = s.seaOn && view.position[1] >= s.seaHeight;
    gfx::Device* const device = bridge::device();
    if (!device || (!s.seaDrawn && !gpuscene::drawsWater()))
        return;
    s.drawing = true;
    simulate(cmd, *device);
}

gpu::WaterFrame frame()
{
    State& s = state();
    gpu::WaterFrame f{};
    gfx::Device* const device = bridge::device();
    if (!device)
        return f;
    if (s.simulated)
    {
        f.cascades = {device->descriptor(s.cascades[0]), device->descriptor(s.cascades[1]),
                      device->descriptor(s.cascades[2]), s.sampler};
        f.scales = {1.0f / kCascadeSize[0], 1.0f / kCascadeSize[1], 1.0f / kCascadeSize[2], s.unresolvedSlope};
    }
    f.refs.w = s.clampSampler;
    f.ground.x = heightfield::table();
    // BF2_REND_VK_WATER_DEBUG=1: the ground's sun map is not read (full sun), for comparing the
    // highlight with and without the terrain's shadow.
    static const bool noSunMap = [] {
        const char* const debug = std::getenv("BF2_REND_VK_WATER_DEBUG");
        const bool on = debug && std::atoi(debug) == 1;
        if (on)
            logf("debug: the ground's sun map is not read (BF2_REND_VK_WATER_DEBUG=1)");
        return on;
    }();
    if (s.sunMap.texture && !noSunMap)
    {
        f.refs.y = device->descriptor(s.sunMap.texture);
        f.refs.z = s.sunMap.channel;
        f.sunMap = {s.sunMap.originX, s.sunMap.originZ, s.sunMap.spacingX != 0.0f ? 1.0f / s.sunMap.spacingX : 0.0f,
                    s.sunMap.spacingZ != 0.0f ? 1.0f / s.sunMap.spacingZ : 0.0f};
    }
    return f;
}

namespace {

void drawSea(gfx::CommandList& cmd, gfx::Pipeline pipeline)
{
    State& s = state();
    const uint32_t address = material::address(s.seaInstance);
    if (!s.seaDrawn || !pipeline || address == ~0u)
        return;
    const scene::FrameRef frame = scene::frame();
    SeaPush push{frame.buffer, frame.offset, material::buffer(), address, s.seaHeight, kSeaSegments, {0, 0}};
    cmd.setPipeline(pipeline);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(kSeaSegments * 3);
}

} // namespace

void draw(gfx::CommandList& cmd)
{
    State& s = state();
    if (!s.drawing || !scene::shadeWater())
        return;
    cmd.beginTiming("water surface");
    gpuscene::draw(cmd, gpuscene::Bucket::water);
    drawSea(cmd, s.sea);
    cmd.endTiming();
    if (!scene::writeDepth())
        return;
    gpuscene::draw(cmd, gpuscene::Bucket::waterDepth);
    drawSea(cmd, s.seaDepth);
    scene::readDepth();
}

void endFrame()
{
    State& s = state();
    if (gfx::Device* const device = bridge::device())
    {
        device->addCount("water drawn", s.drawing ? 1 : 0);
        device->addCount("water sea", s.drawing && s.seaDrawn ? 1 : 0);
        device->addCount("water bodies", s.liveBodies);
    }
    s.drawing = false;
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (device)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "watersim";
        cd.entry = "csRows";
        cd.name = "water rows";
        s.rows = device->createComputePipeline(cd);
        cd.entry = "csColumns";
        cd.name = "water columns";
        s.columns = device->createComputePipeline(cd);
        cd.entry = "csMips";
        cd.name = "water mips";
        s.mips = device->createComputePipeline(cd);

        // The sea: the water pass's state (Scene.cpp, kWaterPass), both faces.
        gfx::PipelineDesc pd;
        pd.name = "water sea";
        pd.module = "waterscene";
        pd.vertexEntry = "vsSea";
        pd.fragmentEntry = "psSea";
        pd.cull = gfx::CullMode::none;
        pd.colourCount = 1;
        pd.colourFormats[0] = scene::kColourFormat;
        gfx::BlendState& b = pd.blend[0];
        b.enable = true;
        b.srcColour = gfx::BlendFactor::one;
        b.dstColour = gfx::BlendFactor::src1Colour;
        b.srcAlpha = gfx::BlendFactor::zero;
        b.dstAlpha = gfx::BlendFactor::one;
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = true;
        pd.depthStencil.depthWrite = false;
        pd.depthStencil.depthCompare = scene::kDepthCompare;
        s.sea = device->createPipeline(pd);
        // Its depth, with its motion and its share of the mask (M6.4), the colour not written.
        pd.name = "water sea depth";
        pd.fragmentEntry = "psSeaDepth";
        scene::describeTargets(pd, scene::kWritesMotion | scene::kWritesMask);
        pd.blend[0] = gfx::BlendState();
        pd.blend[0].writeMask = 0;
        pd.blend[scene::kMaskTarget] = gfx::BlendState();  // replaced, not kept at its largest
        pd.depthStencil.depthWrite = true;
        s.seaDepth = device->createPipeline(pd);
    }
    // Entries outlive a device's release; material::prepare remakes their pipelines.
    static bool added = false;
    if (added)
        return;
    added = true;
    material::PassEntry entry;
    entry.pass = scene::kWaterPass;
    entry.module = "waterscene";
    material::addEntry(model(), entry);
    entry.pass = scene::kWaterDepthPass;
    entry.vertexEntry = "vsDepth";
    entry.fragmentEntry = "psDepth";
    material::addEntry(model(), entry);
}

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (device)
    {
        for (gfx::Texture& t : s.cascades)
            device->destroy(t);
        device->destroy(s.spectrum);
        device->destroy(s.scratch);
    }
    for (gfx::Texture& t : s.cascades)
        t = gfx::Texture();
    s.spectrum = gfx::Buffer();
    s.scratch = gfx::Buffer();
    s.simulated = false;
    s.spectrumDirty = true;
    s.drawing = false;
}

} // namespace water
} // namespace rendvk
