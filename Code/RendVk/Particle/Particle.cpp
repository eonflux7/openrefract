// rend-rewrite M5.9: GPU particles (Particle.h). Native (README, Rules).
#include "Particle.h"

#include "../D3D9Off/Bridge.h"
#include "../Wind/Wind.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace rendvk {
namespace particle {

namespace {

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    std::fputs("[rend-vk] particle: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

constexpr float kPi = 3.14159265f;
constexpr float kDegrees = kPi / 180.0f;

// Shaders/particlesim.slang, SimPush and SimConstants.
struct SimPush
{
    uint32_t pool;
    uint32_t instances;
    uint32_t emitters;
    uint32_t curves;
    uint32_t lists;       // the frame's instance lists (uint each), in transient memory
    uint32_t listOffset;  // the dispatch's list, from this word of that buffer
    uint32_t listCount;
    uint32_t stats;       // the counts buffer (Stats words)
    uint32_t constants;   // SimConstants
    uint32_t constantsOffset;
    uint32_t depth;       // the last frame's depth (bindless 2D; 0: no depth collisions)
    uint32_t width;
    uint32_t height;
    float dt;
    uint32_t records;     // csKeys: the blended list (GpuScene.h, QuadTarget)
    uint32_t keys;
    uint32_t values;
    uint32_t countBuffer;
    uint32_t countOffset;
    uint32_t capacity;
    uint32_t statsWord;   // csKeys: the word of Stats it counts in
    uint32_t streamInstances;  // csMeshRows: the GPU scene's stream (GpuScene.h, StreamTarget)
    uint32_t streamFirstRow;
    uint32_t streamCapacity;
    uint32_t streamCountBuffer;
    uint32_t streamCountOffset;
    uint32_t shade;       // the sun's visibility map (bindless 2D; 0: none) and its channel
    uint32_t shadeChannel;
    uint32_t sampler;
    uint32_t pad[3];
};
static_assert(sizeof(SimPush) == 128, "SimPush matches particlesim.slang");

struct SimConstants
{
    float previousViewProjection[4][4];  // columns, y down: the last frame's camera
    float previousClipToWorld[4][4];     // its inverse
    float previousDepth[4];              // near, far, 1 for a perspective view
    float camera[4];                     // this frame's camera position, near
    float planes[6][4];                  // this frame's view planes
    float wind[4];                       // the wind's velocity, metres per second
    float shade[4];                      // the visibility map: origin x, z, 1 / spacing x, z
    float passThrough[2][4];             // setPassThroughHeights; kNoHeight where unused (M5.11)
};
static_assert(sizeof(SimConstants) == 320, "SimConstants matches particlesim.slang");

// An unused pass-through height: no depth point lies there.
constexpr float kNoHeight = 1e30f;

// The counts the passes write (Stats words), read back.
struct GpuCounts
{
    uint32_t alive;
    uint32_t keys;
    uint32_t overlayKeys;
    uint32_t meshRows;
    uint32_t meshDropped;
    uint32_t pad[3];
};
constexpr uint32_t kStatKeys = 4;
constexpr uint32_t kStatOverlayKeys = 8;
constexpr uint32_t kCountsRing = 3;

struct EmitterSlot
{
    uint32_t generation = 0;
    bool live = false;
    std::string name;
    Desc desc;  // its spawning and lifetime settings; texture and mesh handles kept for the record
    float longestLife = 0.0f;
    uint32_t ring = 0;
    uint32_t instances = 0;  // live instances of it
};

struct InstanceSlot
{
    uint32_t generation = 0;
    bool live = false;
    uint32_t emitter = 0;
    float transform[16];
    float previous[16];   // as the last frame's update left it
    bool hasPrevious = false;
    bool hasPlane = false;
    Plane plane;
    Layer layer = Layer::world;
    float opacity = 1.0f;
    float spawnScale = 1.0f;
    float speedScale = 1.0f;
    float sizeScale = 1.0f;
    float timeScale = 1.0f;
    bool hasVelocity = false;
    float velocity[3] = {0.0f, 0.0f, 0.0f};
    bool prewarmed = false;    // its prewarm has been spawned
    double spawnFrom = 0.0;    // this frame's spawning window, on its clock
    double spawnUntil = 0.0;
    double spawnSpan = 0.0;    // the seconds this frame's new particles' ages spread over
    uint32_t seed = 0;
    uint32_t ringFirst = 0;
    uint32_t ringSize = 0;
    uint32_t head = 0;        // spawns so far
    uint32_t frameFirst = 0;  // this frame's
    uint32_t frameCount = 0;
    double age = 0.0;         // seconds since it was added
    double rateCarry = 0.0;   // fractions of a particle owed
    double burstCarry = 0.0;
    uint32_t burstNext[Desc::kMaxBursts] = {};
    double lastSpawn = -1.0;  // its age at its last spawn; below 0: none yet
    bool stopped = false;
    bool released = false;
};

// Free runs of the pool, by first slot, coalesced.
struct Run
{
    uint32_t first;
    uint32_t size;
};

struct State
{
    std::vector<float> passThrough;  // setPassThroughHeights (M5.11)
    std::vector<EmitterSlot> emitters = std::vector<EmitterSlot>(kMaxEmitters);
    std::vector<uint32_t> freeEmitters;
    std::vector<gpu::ParticleEmitterRecord> emitterRecords = std::vector<gpu::ParticleEmitterRecord>(kMaxEmitters);
    std::vector<gpu::float4> curveRows = std::vector<gpu::float4>(size_t(kMaxEmitters) * gpu::kParticleCurveRows);
    std::vector<uint32_t> dirtyEmitters;
    bool meshesChanged = false;

    std::vector<InstanceSlot> instances = std::vector<InstanceSlot>(kMaxInstances);
    std::vector<gpu::ParticleInstanceRecord> instanceRecords =
        std::vector<gpu::ParticleInstanceRecord>(kMaxInstances);
    std::vector<uint32_t> live;  // live instance slots
    uint32_t nextSeed = 0x9E3779B9u;

    std::vector<Run> freeRuns{Run{0, kPoolCapacity}};
    std::vector<Run> clearRuns;  // rings taken since the last update, cleared before its passes
    uint32_t ringSlots = 0;
    bool poolFullLogged = false;
    bool instancesFullLogged = false;

    double pending = 0.0;  // seconds advanced since the last update
    Shade shade;
    uint32_t spawned = 0;

    // The frame's lists (update()), as instance slots: spawning, simulated, keyed (world, overlay)
    // and mesh particles'.
    std::vector<uint32_t> lists;
    uint32_t spawnOffset = 0, spawnCount = 0;
    uint32_t liveOffset = 0, liveCount = 0;
    uint32_t worldOffset = 0, worldCount = 0;
    uint32_t overlayOffset = 0, overlayCount = 0;
    uint32_t meshOffset = 0, meshCount = 0;
    gfx::TransientAllocation listBlock;
    gfx::TransientAllocation constantBlock;
    bool simulated = false;  // update() ran its passes this frame
    bool counted = false;    // and the last frame: its counts wait to be copied
    float frameDt = 0.0f;

    // The GPU side.
    gfx::Buffer poolBuffer;
    gfx::Buffer emitterBuffer;
    gfx::Buffer curveBuffer;
    gfx::Buffer instanceBuffer;
    gfx::Buffer countBuffer;
    gfx::Buffer countReadback[kCountsRing];
    uint64_t countFrame[kCountsRing] = {};
    uint64_t frame = 0;
    GpuCounts counts{};
    gfx::Pipeline update, emit, keys, meshRows;
    uint32_t sampler = 0;
    bool uploadAll = true;
    bool ready = false;

    // The mesh particles' stream and the variants it lists.
    gpuscene::StreamId stream;
    std::vector<gpuscene::StreamVariant> streamVariants;
};

State& state()
{
    static State s;
    return s;
}

// ------------------------------------------------------------------------------------------ pool

bool takeRun(uint32_t size, uint32_t& first)
{
    State& s = state();
    for (size_t i = 0; i < s.freeRuns.size(); ++i)
        if (s.freeRuns[i].size >= size)
        {
            first = s.freeRuns[i].first;
            s.freeRuns[i].first += size;
            s.freeRuns[i].size -= size;
            if (s.freeRuns[i].size == 0)
                s.freeRuns.erase(s.freeRuns.begin() + std::ptrdiff_t(i));
            s.ringSlots += size;
            return true;
        }
    return false;
}

void giveRun(uint32_t first, uint32_t size)
{
    State& s = state();
    if (!size)
        return;
    s.ringSlots -= size;
    auto at = std::lower_bound(s.freeRuns.begin(), s.freeRuns.end(), first,
                               [](const Run& r, uint32_t f) { return r.first < f; });
    at = s.freeRuns.insert(at, Run{first, size});
    // Coalesce with the run after it, then with the one before.
    const size_t i = size_t(at - s.freeRuns.begin());
    if (i + 1 < s.freeRuns.size() && s.freeRuns[i].first + s.freeRuns[i].size == s.freeRuns[i + 1].first)
    {
        s.freeRuns[i].size += s.freeRuns[i + 1].size;
        s.freeRuns.erase(s.freeRuns.begin() + std::ptrdiff_t(i + 1));
    }
    if (i > 0 && s.freeRuns[i - 1].first + s.freeRuns[i - 1].size == s.freeRuns[i].first)
    {
        s.freeRuns[i - 1].size += s.freeRuns[i].size;
        s.freeRuns.erase(s.freeRuns.begin() + std::ptrdiff_t(i));
    }
}

// --------------------------------------------------------------------------------- emitters

EmitterSlot* emitterOf(EmitterId id)
{
    State& s = state();
    if (!id || id.index >= kMaxEmitters)
        return nullptr;
    EmitterSlot& e = s.emitters[id.index];
    return e.live && e.generation == id.generation ? &e : nullptr;
}

InstanceSlot* instanceOf(InstanceId id)
{
    State& s = state();
    if (!id || id.index >= kMaxInstances)
        return nullptr;
    InstanceSlot& i = s.instances[id.index];
    return i.live && i.generation == id.generation ? &i : nullptr;
}

// A curve's value at `age`, linear between its keys; 1 without keys.
template <typename C>
float curveAt(const C& c, uint32_t channel, float age, uint32_t channels)
{
    auto value = [&](uint32_t k) {
        if (channels == 1)
            return reinterpret_cast<const float*>(c.value)[k];
        return reinterpret_cast<const float*>(c.value)[k * channels + channel];
    };
    const uint32_t n = std::min<uint32_t>(c.count, C::kMaxKeys);
    if (n == 0)
        return 1.0f;
    if (age <= c.age[0])
        return value(0);
    for (uint32_t k = 1; k < n; ++k)
        if (age <= c.age[k])
        {
            const float span = c.age[k] - c.age[k - 1];
            const float t = span > 0.0f ? (age - c.age[k - 1]) / span : 1.0f;
            return value(k - 1) + (value(k) - value(k - 1)) * t;
        }
    return value(n - 1);
}

// The emitter's record and its curve rows.
void writeEmitter(uint32_t index, const Desc& d)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gpu::ParticleEmitterRecord& r = s.emitterRecords[index];
    r = gpu::ParticleEmitterRecord{};
    uint32_t flags = 0;
    if (d.collision != Collision::none && !d.localSpace)
    {
        if (d.collideDepth)
            flags |= gpu::kParticleCollideDepth;
        if (d.collidePlane)
            flags |= gpu::kParticleCollidePlane;
        if (d.collision == Collision::die)
            flags |= gpu::kParticleCollideDie;
    }
    if (d.holdToPlane && !d.localSpace)
        flags |= gpu::kParticleHoldToPlane;
    if (d.localSpace)
        flags |= gpu::kParticleLocalSpace;
    if (d.framesOverLife)
        flags |= gpu::kParticleFrameOverLife;
    else if (d.randomFrame)
        flags |= gpu::kParticleFrameRandom;
    if (d.outward)
        flags |= gpu::kParticleOutward;
    r.kinds = {uint32_t(d.shape), uint32_t(d.draw), flags, index * gpu::kParticleCurveRows};
    r.extent = {d.extent[0], d.extent[1], d.extent[2], d.inherit};
    float dir[3] = {d.direction[0], d.direction[1], d.direction[2]};
    const float length = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (length > 0.0f)
        for (float& v : dir)
            v /= length;
    else
        dir[1] = 1.0f;
    const float cone = std::min(std::max(d.coneAngle, 0.0f), 180.0f);
    r.direction = {dir[0], dir[1], dir[2], std::cos(cone * kDegrees)};
    r.speedLife = {d.speed[0], std::max(d.speed[1], d.speed[0]), std::max(d.lifetime[0], 1e-3f),
                   std::max(d.lifetime[1], std::max(d.lifetime[0], 1e-3f))};
    r.sizeRotation = {d.size[0], std::max(d.size[1], d.size[0]), d.rotation[0] * kDegrees,
                      d.rotation[1] * kDegrees};
    r.spin = {d.spin[0] * kDegrees, d.spin[1] * kDegrees, std::max(d.stretch, 0.0f),
              std::min(std::max(d.volume, 0.0f), 1.0f)};
    r.colourA = {d.colourA[0], d.colourA[1], d.colourA[2], d.colourA[3]};
    r.colourB = {d.colourB[0], d.colourB[1], d.colourB[2], d.colourB[3]};
    r.forces = {d.gravity[0], d.gravity[1], d.gravity[2], std::max(d.drag, 0.0f)};
    r.collision = {d.wind, std::min(std::max(d.bounce, 0.0f), 1.0f), std::min(std::max(d.friction, 0.0f), 1.0f),
                   std::max(d.radius, 0.0f)};
    r.light = {std::max(d.lit, 0.0f), std::max(d.emission, 0.0f), std::min(std::max(d.additive, 0.0f), 1.0f),
               std::max(d.softness, 0.0f)};
    const uint32_t columns = std::max(d.frameColumns, 1u), rows = std::max(d.frameRows, 1u);
    r.texture = {d.texture && device ? device->descriptor(d.texture, gfx::TextureView::srgb) : 0u, columns, rows,
                 std::min(std::max(d.frameCount, 1u), columns * rows)};
    r.frames = {std::max(d.framesPerSecond, 0.0f), std::max(d.ribbonTiling, 0.0f), d.pivot[0], d.pivot[1]};
    float meshRadius = std::max(d.meshRadius, 0.0f);
    uint32_t radiusBits = 0;
    std::memcpy(&radiusBits, &meshRadius, 4);
    r.mesh = {d.mesh.index, d.variant, radiusBits, 0u};
    r.shape2 = {std::max(d.innerRadius, 0.0f), std::min(std::max(d.arc, 0.0f), 360.0f) * kDegrees,
                std::max(d.aspect, 0.01f), std::max(d.minPixels, 0.0f)};
    r.forces2 = {std::max(d.quadraticDrag, 0.0f), 0.0f, 0.0f, 0.0f};

    gpu::float4* const rows0 = &s.curveRows[size_t(index) * gpu::kParticleCurveRows];
    gpu::float4* const rows1 = rows0 + gpu::kParticleCurveSamples;
    for (uint32_t i = 0; i < gpu::kParticleCurveSamples; ++i)
    {
        const float age = float(i) / float(gpu::kParticleCurveSamples - 1);
        rows0[i] = {curveAt(d.colourCurve, 0, age, 3), curveAt(d.colourCurve, 1, age, 3),
                    curveAt(d.colourCurve, 2, age, 3), curveAt(d.opacityCurve, 0, age, 1)};
        rows1[i] = {curveAt(d.sizeCurve, 0, age, 1), curveAt(d.spinCurve, 0, age, 1),
                    curveAt(d.gravityCurve, 0, age, 1), curveAt(d.dragCurve, 0, age, 1)};
    }
    s.dirtyEmitters.push_back(index);
}

// The ring an instance of `d` reserves.
uint32_t ringOf(const Desc& d, float longestLife)
{
    if (d.capacity)
        return std::min(d.capacity, kMaxRing);
    double n = (double(d.rate) + double(d.perMetre) * kAssumedSpeed) * longestLife;
    for (uint32_t b = 0; b < std::min(d.burstCount, Desc::kMaxBursts); ++b)
    {
        const Burst& burst = d.bursts[b];
        // Bursts that repeat within a lifetime overlap.
        double overlap = 1.0;
        if (burst.interval > 0.0f && burst.repeats != 0)
            overlap = std::ceil(longestLife / burst.interval) + 1.0;
        if (burst.repeats > 0)
            overlap = std::min(overlap, double(burst.repeats) + 1.0);
        n += double(burst.count) * overlap;
    }
    n = std::ceil(n * 1.1) + 4.0;
    return uint32_t(std::min(std::max(n, 4.0), double(kMaxRing)));
}

// --------------------------------------------------------------------------------- instances

uint32_t hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

void dropInstance(uint32_t index)
{
    State& s = state();
    InstanceSlot& i = s.instances[index];
    if (!i.live)
        return;
    giveRun(i.ringFirst, i.ringSize);
    if (i.emitter < kMaxEmitters && s.emitters[i.emitter].live)
        --s.emitters[i.emitter].instances;
    i.live = false;
    i.ringSize = 0;
    s.live.erase(std::find(s.live.begin(), s.live.end(), index));
}

bool spawning(const InstanceSlot& i, const Desc& d)
{
    return !i.stopped && (d.duration <= 0.0f || i.age < double(d.delay) + double(d.duration));
}

bool isFinished(const InstanceSlot& i, const EmitterSlot& e)
{
    if (spawning(i, e.desc))
        return false;
    return i.lastSpawn < 0.0 || i.age - i.lastSpawn >= double(e.longestLife);
}

// Counts the frame's spawns of instance `i` over `dt` seconds, which moved `moved` metres.
// The first frame that reaches the delay also spawns the prewarm (Desc::prewarm).
uint32_t countSpawns(InstanceSlot& i, const Desc& d, double dt, double moved)
{
    const double start = i.age;
    double end = i.age + dt;
    i.spawnSpan = dt;
    if (!i.prewarmed && !i.stopped && end >= double(d.delay) && d.prewarm > 0.0f)
    {
        end += double(d.prewarm);
        i.spawnSpan += double(d.prewarm);
    }
    if (end >= double(d.delay))
        i.prewarmed = true;
    i.age = end;
    i.spawnFrom = i.spawnUntil = start;
    if (i.stopped)
        return 0;
    const double from = std::max(start, double(d.delay));
    const double until = d.duration > 0.0f ? std::min(end, double(d.delay) + double(d.duration)) : end;
    if (until <= from)
        return 0;
    i.spawnFrom = from;
    i.spawnUntil = until;
    const double scale = std::max(i.spawnScale, 0.0f);
    double count = i.rateCarry;
    if (until > from)
        count += double(d.rate) * scale * (until - from);
    count += double(d.perMetre) * scale * moved;
    double n = std::floor(count);
    i.rateCarry = count - n;
    // Bursts whose time falls in [start, end).
    double bursts = i.burstCarry;
    for (uint32_t b = 0; b < std::min(d.burstCount, Desc::kMaxBursts); ++b)
    {
        const Burst& burst = d.bursts[b];
        for (;;)
        {
            const uint32_t k = i.burstNext[b];
            if (burst.repeats >= 0 && k > uint32_t(burst.repeats))
                break;
            if (k > 0 && burst.interval <= 0.0f)
                break;
            const double t = double(d.delay) + double(burst.time) + double(k) * double(burst.interval);
            if (t >= end || (d.duration > 0.0f && t >= double(d.delay) + double(d.duration)))
                break;
            bursts += double(burst.count) * scale;
            ++i.burstNext[b];
        }
    }
    const double burstN = std::floor(bursts);
    i.burstCarry = bursts - burstN;
    n += burstN;
    return uint32_t(std::min(n, double(i.ringSize)));
}

// Desc::speedOverDuration at the instance's spawning time `t`.
float speedFactor(const Desc& d, double t)
{
    if (!d.speedOverDuration.count)
        return 1.0f;
    const float share = d.duration > 0.0f ? float((t - double(d.delay)) / double(d.duration)) : 0.0f;
    return std::max(curveAt(d.speedOverDuration, 0, std::min(std::max(share, 0.0f), 1.0f), 1), 0.0f);
}

void columns(const float* m, gpu::float4 out[3])
{
    for (int j = 0; j < 3; ++j)
        out[j] = {m[0 * 4 + j], m[1 * 4 + j], m[2 * 4 + j], m[3 * 4 + j]};
}

// ---------------------------------------------------------------------------------- GPU side

gfx::Buffer makeBuffer(gfx::Device& device, uint64_t size, const char* name, gfx::Memory memory = gfx::Memory::gpu)
{
    gfx::BufferDesc bd;
    bd.size = size;
    bd.usage = gfx::BufferUsage::storage;
    bd.memory = memory;
    bd.name = name;
    return device.createBuffer(bd);
}

bool makeBuffers()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.ready)
        return true;
    if (!device)
        return false;
    auto make = [&](gfx::Buffer& b, uint64_t size, const char* name) {
        if (!b)
            b = makeBuffer(*device, size, name);
        return bool(b);
    };
    if (!make(s.poolBuffer, uint64_t(kPoolCapacity) * sizeof(gpu::ParticleRecord), "particle pool") ||
        !make(s.emitterBuffer, uint64_t(kMaxEmitters) * sizeof(gpu::ParticleEmitterRecord), "particle emitters") ||
        !make(s.curveBuffer, uint64_t(kMaxEmitters) * gpu::kParticleCurveRows * 16, "particle curves") ||
        !make(s.instanceBuffer, uint64_t(kMaxInstances) * sizeof(gpu::ParticleInstanceRecord), "particle instances") ||
        !make(s.countBuffer, sizeof(GpuCounts), "particle counts"))
        return false;  // logged by the graphics layer; release() drops what was made
    for (uint32_t i = 0; i < kCountsRing; ++i)
        if (!s.countReadback[i])
            s.countReadback[i] = makeBuffer(*device, sizeof(GpuCounts), "particle counts readback", gfx::Memory::readback);
    auto pipeline = [&](gfx::Pipeline& p, const char* entry, const char* name) {
        if (p)
            return;
        gfx::ComputePipelineDesc cd;
        cd.module = "particlesim";
        cd.entry = entry;
        cd.name = name;
        p = device->createComputePipeline(cd);
    };
    pipeline(s.update, "csUpdate", "particle update");
    pipeline(s.emit, "csEmit", "particle emit");
    pipeline(s.keys, "csKeys", "particle keys");
    pipeline(s.meshRows, "csMeshRows", "particle mesh rows");
    gfx::SamplerDesc sd;
    sd.addressU = gfx::AddressMode::clamp;
    sd.addressV = gfx::AddressMode::clamp;
    sd.addressW = gfx::AddressMode::clamp;
    sd.maxAnisotropy = 4;
    s.sampler = device->sampler(sd);
    s.uploadAll = true;
    s.ready = s.update && s.emit && s.keys && s.meshRows;
    if (s.ready)
    {
        // The pool starts dead: a ring's slots are read before its first spawns reach them.
        // (Uploaded in pieces; the buffer is 4 MB.)
        static const std::vector<uint8_t> zeros(1 << 20, 0);
        const uint64_t bytes = uint64_t(kPoolCapacity) * sizeof(gpu::ParticleRecord);
        for (uint64_t at = 0; at < bytes; at += zeros.size())
            device->upload(s.poolBuffer, at, zeros.data(), std::min<uint64_t>(zeros.size(), bytes - at));
    }
    return s.ready;
}

SimPush basePush(gfx::Device& device)
{
    State& s = state();
    SimPush p{};
    p.pool = device.descriptor(s.poolBuffer);
    p.instances = device.descriptor(s.instanceBuffer);
    p.emitters = device.descriptor(s.emitterBuffer);
    p.curves = device.descriptor(s.curveBuffer);
    p.lists = device.descriptor(s.listBlock.buffer);
    p.stats = device.descriptor(s.countBuffer);
    p.constants = device.descriptor(s.constantBlock.buffer);
    p.constantsOffset = static_cast<uint32_t>(s.constantBlock.offset);
    p.dt = s.frameDt;
    p.shade = s.shade.texture ? device.descriptor(s.shade.texture) : 0u;
    p.shadeChannel = s.shade.channel;
    p.sampler = s.sampler;
    return p;
}

// The quad writer (gpuscene::setQuadWriter): the keys of the list's instances.
void writeQuads(gfx::CommandList& cmd, const gpuscene::QuadTarget& target, void*)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.simulated || !device)
        return;
    const bool overlay = target.list == gpuscene::QuadList::overlay;
    const uint32_t count = overlay ? s.overlayCount : s.worldCount;
    if (!count)
        return;
    SimPush p = basePush(*device);
    p.listOffset = static_cast<uint32_t>((s.listBlock.offset + (overlay ? s.overlayOffset : s.worldOffset)) / 4);
    p.listCount = count;
    p.records = target.records;
    p.keys = target.keys;
    p.values = target.values;
    p.countBuffer = target.countBuffer;
    p.countOffset = target.countOffset;
    p.capacity = target.capacity;
    p.statsWord = overlay ? kStatOverlayKeys : kStatKeys;
    cmd.dispatch(s.keys, &p, sizeof(p), count, 1, 1, overlay ? "particle keys overlay" : "particle keys");
}

// The mesh particles' stream writer (gpuscene::StreamDesc::writer).
void writeMeshRows(gfx::CommandList& cmd, const gpuscene::StreamTarget& target, void*)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.simulated || !device || !s.meshCount)
        return;
    SimPush p = basePush(*device);
    p.listOffset = static_cast<uint32_t>((s.listBlock.offset + s.meshOffset) / 4);
    p.listCount = s.meshCount;
    p.streamInstances = target.instanceBuffer;
    p.streamFirstRow = target.firstRow;
    p.streamCapacity = target.capacity;
    p.streamCountBuffer = target.countBuffer;
    p.streamCountOffset = target.countOffset;
    cmd.dispatch(s.meshRows, &p, sizeof(p), s.meshCount, 1, 1, "particle mesh rows");
}

// Makes the mesh particles' stream again when the mesh emitters changed: it lists every live mesh
// emitter's variant.
void updateStream()
{
    State& s = state();
    std::vector<gpuscene::StreamVariant> variants;
    for (const EmitterSlot& e : s.emitters)
        if (e.live && e.desc.draw == Draw::mesh && gpuscene::alive(e.desc.mesh))
        {
            const bool listed = std::any_of(variants.begin(), variants.end(), [&](const gpuscene::StreamVariant& v) {
                return v.mesh.index == e.desc.mesh.index && v.mesh.generation == e.desc.mesh.generation &&
                       v.variant == e.desc.variant;
            });
            if (!listed)
                variants.push_back(gpuscene::StreamVariant{e.desc.mesh, e.desc.variant});
        }
    // A listed mesh that went removes the stream with it (GpuScene.h).
    bool stale = false;
    for (const gpuscene::StreamVariant& v : s.streamVariants)
        stale = stale || !gpuscene::alive(v.mesh);
    if (!s.meshesChanged && !stale)
        return;
    s.meshesChanged = false;
    const bool same = !stale && variants.size() == s.streamVariants.size() &&
                      std::equal(variants.begin(), variants.end(), s.streamVariants.begin(),
                                 [](const gpuscene::StreamVariant& a, const gpuscene::StreamVariant& b) {
                                     return a.mesh.index == b.mesh.index && a.mesh.generation == b.mesh.generation &&
                                            a.variant == b.variant;
                                 });
    if (same)
        return;
    gpuscene::removeStream(s.stream);
    s.stream = gpuscene::StreamId();
    s.streamVariants = variants;
    if (variants.empty())
        return;
    gpuscene::StreamDesc sd;
    sd.variants = variants.data();
    sd.variantCount = static_cast<uint32_t>(variants.size());
    sd.capacity = kMeshRows;
    sd.writer = writeMeshRows;
    sd.name = "mesh particles";
    s.stream = gpuscene::addStream(sd);
}

} // namespace

// ------------------------------------------------------------------------------------- API

EmitterId addEmitter(const Desc& desc)
{
    State& s = state();
    const char* name = desc.name ? desc.name : "(unnamed)";
    const bool spawns = desc.rate > 0.0f || desc.perMetre > 0.0f ||
                        std::any_of(desc.bursts, desc.bursts + std::min(desc.burstCount, Desc::kMaxBursts),
                                    [](const Burst& b) { return b.count > 0; });
    if (!spawns || std::max(desc.lifetime[0], desc.lifetime[1]) <= 0.0f)
    {
        logf("emitter %s spawns nothing or lives no time; not added", name);
        return EmitterId();
    }
    if (desc.draw == Draw::mesh && !gpuscene::alive(desc.mesh))
    {
        logf("emitter %s draws a mesh that is not live; not added", name);
        return EmitterId();
    }
    uint32_t index = kMaxEmitters;
    if (!s.freeEmitters.empty())
    {
        index = s.freeEmitters.back();
        s.freeEmitters.pop_back();
    }
    else
        for (uint32_t i = 0; i < kMaxEmitters && index == kMaxEmitters; ++i)
            if (!s.emitters[i].live && s.emitters[i].generation == 0)
                index = i;
    if (index == kMaxEmitters)
    {
        logf("emitter %s: all %u emitters are in use; not added", name, kMaxEmitters);
        return EmitterId();
    }
    EmitterSlot& e = s.emitters[index];
    e.generation = e.generation + 1 ? e.generation + 1 : 1;
    e.live = true;
    e.name = name;
    e.desc = desc;
    e.desc.name = nullptr;
    e.desc.burstCount = std::min(desc.burstCount, Desc::kMaxBursts);
    e.longestLife = std::max(desc.lifetime[0], desc.lifetime[1]);
    e.ring = ringOf(e.desc, e.longestLife);
    e.instances = 0;
    writeEmitter(index, e.desc);
    if (desc.draw == Draw::mesh)
        s.meshesChanged = true;
    return EmitterId{index, e.generation};
}

void removeEmitter(EmitterId id)
{
    State& s = state();
    EmitterSlot* const e = emitterOf(id);
    if (!e)
        return;
    for (size_t k = s.live.size(); k > 0; --k)
    {
        const uint32_t index = s.live[k - 1];
        if (s.instances[index].emitter == id.index)
            dropInstance(index);
    }
    if (e->desc.draw == Draw::mesh)
        s.meshesChanged = true;
    e->live = false;
    e->desc = Desc();
    s.freeEmitters.push_back(id.index);
}

bool alive(EmitterId id)
{
    return emitterOf(id) != nullptr;
}

InstanceId addInstance(const InstanceDesc& desc)
{
    State& s = state();
    EmitterSlot* const e = emitterOf(desc.emitter);
    if (!e || !desc.transform)
    {
        logf("an instance of %s is not added", e ? "an emitter without a transform" : "a stale emitter");
        return InstanceId();
    }
    uint32_t index = kMaxInstances;
    for (uint32_t i = 0; i < kMaxInstances; ++i)
        if (!s.instances[i].live)
        {
            index = i;
            break;
        }
    uint32_t first = 0;
    if (index == kMaxInstances || !takeRun(e->ring, first))
    {
        bool& logged = index == kMaxInstances ? s.instancesFullLogged : s.poolFullLogged;
        if (!logged)
            logf("an instance of %s is not added: %s (logged once)", e->name.c_str(),
                 index == kMaxInstances ? "all instances are in use" : "the pool has no run for its ring");
        logged = true;
        return InstanceId();
    }
    InstanceSlot& i = s.instances[index];
    const uint32_t generation = i.generation + 1 ? i.generation + 1 : 1;
    i = InstanceSlot();
    i.generation = generation;
    i.live = true;
    i.emitter = desc.emitter.index;
    std::memcpy(i.transform, desc.transform, sizeof(i.transform));
    std::memcpy(i.previous, desc.transform, sizeof(i.previous));
    i.hasPlane = desc.hasPlane;
    i.plane = desc.plane;
    i.layer = desc.layer;
    i.opacity = desc.opacity;
    i.spawnScale = desc.spawnScale;
    i.speedScale = desc.speedScale;
    i.sizeScale = desc.sizeScale;
    i.timeScale = desc.timeScale;
    s.nextSeed = hash(s.nextSeed + 0x632BE5ABu);
    i.seed = desc.seed ? desc.seed : s.nextSeed;
    i.ringFirst = first;
    i.ringSize = e->ring;
    // The ring may hold an earlier instance's particles.
    s.clearRuns.push_back(Run{first, e->ring});
    ++e->instances;
    s.live.push_back(index);
    return InstanceId{index, generation};
}

void setTransform(InstanceId id, const float* transform)
{
    if (InstanceSlot* const i = instanceOf(id))
        if (transform)
            std::memcpy(i->transform, transform, sizeof(i->transform));
}

void setPlane(InstanceId id, const Plane* plane)
{
    if (InstanceSlot* const i = instanceOf(id))
    {
        i->hasPlane = plane != nullptr;
        if (plane)
            i->plane = *plane;
    }
}

void setOpacity(InstanceId id, float v)
{
    if (InstanceSlot* const i = instanceOf(id))
        i->opacity = v;
}

void setSpawnScale(InstanceId id, float v)
{
    if (InstanceSlot* const i = instanceOf(id))
        i->spawnScale = v;
}

void setSpeedScale(InstanceId id, float v)
{
    if (InstanceSlot* const i = instanceOf(id))
        i->speedScale = v;
}

void setSizeScale(InstanceId id, float v)
{
    if (InstanceSlot* const i = instanceOf(id))
        i->sizeScale = v;
}

void setTimeScale(InstanceId id, float v)
{
    if (InstanceSlot* const i = instanceOf(id))
        i->timeScale = v;
}

void setVelocity(InstanceId id, const float* velocity)
{
    if (InstanceSlot* const i = instanceOf(id))
    {
        i->hasVelocity = velocity != nullptr;
        if (velocity)
            std::memcpy(i->velocity, velocity, sizeof(i->velocity));
    }
}

void setLayer(InstanceId id, Layer layer)
{
    if (InstanceSlot* const i = instanceOf(id))
        i->layer = layer;
}

void stop(InstanceId id)
{
    if (InstanceSlot* const i = instanceOf(id))
        i->stopped = true;
}

void release(InstanceId id)
{
    State& s = state();
    if (InstanceSlot* const i = instanceOf(id))
    {
        // One that spawns until stopped is stopped: it would never finish.
        if (s.emitters[i->emitter].desc.duration <= 0.0f)
            i->stopped = true;
        i->released = true;
        i->generation = i->generation + 1 ? i->generation + 1 : 1;  // the owner's handle goes stale
    }
}

void remove(InstanceId id)
{
    if (instanceOf(id))
        dropInstance(id.index);
}

bool alive(InstanceId id)
{
    return instanceOf(id) != nullptr;
}

bool finished(InstanceId id)
{
    State& s = state();
    const InstanceSlot* const i = instanceOf(id);
    return !i || isFinished(*i, s.emitters[i->emitter]);
}

void clear()
{
    State& s = state();
    while (!s.live.empty())
        dropInstance(s.live.back());
}

void setPassThroughHeights(const float* heights, uint32_t count)
{
    State& s = state();
    if (count > kMaxPassThrough)
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            std::fprintf(stderr, "[rend-vk] particle: %u pass-through heights, the first %u kept (logged once)\n", count,
                         kMaxPassThrough);
            std::fflush(stderr);
        }
        count = kMaxPassThrough;
    }
    s.passThrough.assign(heights, heights + count);
}

void setShade(const Shade& shade)
{
    state().shade = shade;
}

void advance(float seconds)
{
    if (seconds > 0.0f)
        state().pending += seconds;
}

void update(gfx::CommandList& cmd, const scene::View& view)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    s.simulated = false;
    s.spawned = 0;
    ++s.frame;
    // Counts not copied by a frame that ran no passes are dropped.
    const bool counted = s.counted;
    s.counted = false;
    const double dt = std::min(s.pending, 0.25);  // a long stall does not fire a long frame's spawns
    s.pending = 0.0;
    s.frameDt = static_cast<float>(dt);
    updateStream();

    // The counts of the frame that last used this readback (copied the frame after it), which the
    // GPU has finished.
    const uint32_t ring = static_cast<uint32_t>(s.frame % kCountsRing);
    if (device && s.countFrame[ring])
    {
        if (const void* mapped = device->mapped(s.countReadback[ring]))
            std::memcpy(&s.counts, mapped, sizeof(s.counts));
        s.countFrame[ring] = 0;
    }

    // Each live instance: its spawns, its record, the lists it is in; finished released ones go.
    s.lists.clear();
    std::vector<uint32_t> spawningList, liveList, worldList, overlayList, meshList;
    for (size_t k = s.live.size(); k > 0; --k)
    {
        const uint32_t index = s.live[k - 1];
        InstanceSlot& i = s.instances[index];
        const EmitterSlot& e = s.emitters[i.emitter];
        if (i.released && isFinished(i, e))
        {
            dropInstance(index);
            continue;
        }
        const float* t = i.transform;
        const float* p = i.previous;
        const double dx = double(t[12]) - p[12], dy = double(t[13]) - p[13], dz = double(t[14]) - p[14];
        const double moved = std::sqrt(dx * dx + dy * dy + dz * dz);
        // Its clock: the frame's time step times its time scale.
        const double step = dt * double(std::max(i.timeScale, 0.0f));
        i.frameFirst = i.head;
        i.frameCount = countSpawns(i, e.desc, step, moved);
        i.head += i.frameCount;
        if (i.frameCount)
            i.lastSpawn = i.age;
        s.spawned += i.frameCount;

        gpu::ParticleInstanceRecord& r = s.instanceRecords[index];
        columns(i.transform, r.transform);
        columns(i.previous, r.previous);
        const float inv = dt > 0.0 ? float(1.0 / dt) : 0.0f;
        if (i.hasVelocity)
            r.velocity = {i.velocity[0], i.velocity[1], i.velocity[2], float(step)};
        else
            r.velocity = {float(dx) * inv, float(dy) * inv, float(dz) * inv, float(step)};
        r.plane = {i.plane.normal[0], i.plane.normal[1], i.plane.normal[2], i.plane.offset};
        r.ring = {i.ringFirst, i.ringSize, i.frameFirst, i.frameCount};
        r.refs = {i.emitter, (i.layer == Layer::overlay ? gpu::kParticleInstanceOverlay : 0u) |
                                 (i.hasPlane ? gpu::kParticleInstancePlane : 0u),
                  i.seed, 0u};
        r.params = {std::max(i.opacity, 0.0f), i.speedScale, std::max(i.sizeScale, 0.0f), 0.0f};
        r.spawn = {speedFactor(e.desc, i.spawnFrom), speedFactor(e.desc, i.spawnUntil), float(i.spawnSpan), 0.0f};
        std::memcpy(i.previous, i.transform, sizeof(i.previous));

        if (i.frameCount)
            spawningList.push_back(index);
        liveList.push_back(index);
        if (e.desc.draw == Draw::mesh)
            meshList.push_back(index);
        else if (i.layer == Layer::overlay)
            overlayList.push_back(index);
        else
            worldList.push_back(index);
    }
    if (!device || s.live.empty() || !makeBuffers())
    {
        s.counts = GpuCounts{};
        return;
    }
    s.counted = counted;

    // The changes: emitters added since the last frame, and every live instance's record (the
    // highest live slot bounds the run).
    if (s.uploadAll)
    {
        device->upload(s.emitterBuffer, 0, s.emitterRecords.data(), s.emitterRecords.size() * sizeof(gpu::ParticleEmitterRecord));
        device->upload(s.curveBuffer, 0, s.curveRows.data(), s.curveRows.size() * 16);
        s.uploadAll = false;
    }
    else
    {
        std::sort(s.dirtyEmitters.begin(), s.dirtyEmitters.end());
        s.dirtyEmitters.erase(std::unique(s.dirtyEmitters.begin(), s.dirtyEmitters.end()), s.dirtyEmitters.end());
        for (uint32_t index : s.dirtyEmitters)
        {
            device->upload(s.emitterBuffer, uint64_t(index) * sizeof(gpu::ParticleEmitterRecord), &s.emitterRecords[index],
                           sizeof(gpu::ParticleEmitterRecord));
            device->upload(s.curveBuffer, uint64_t(index) * gpu::kParticleCurveRows * 16,
                           &s.curveRows[size_t(index) * gpu::kParticleCurveRows], gpu::kParticleCurveRows * 16);
        }
    }
    s.dirtyEmitters.clear();
    const uint32_t highest = *std::max_element(s.live.begin(), s.live.end()) + 1;
    device->upload(s.instanceBuffer, 0, s.instanceRecords.data(), uint64_t(highest) * sizeof(gpu::ParticleInstanceRecord));

    // The frame's lists, one run each in transient memory.
    auto append = [&s](const std::vector<uint32_t>& list, uint32_t& offset, uint32_t& count) {
        offset = static_cast<uint32_t>(s.lists.size() * 4);
        count = static_cast<uint32_t>(list.size());
        s.lists.insert(s.lists.end(), list.begin(), list.end());
    };
    append(spawningList, s.spawnOffset, s.spawnCount);
    append(liveList, s.liveOffset, s.liveCount);
    append(worldList, s.worldOffset, s.worldCount);
    append(overlayList, s.overlayOffset, s.overlayCount);
    append(meshList, s.meshOffset, s.meshCount);
    s.listBlock = device->transient(s.lists.size() * 4, 16);
    s.constantBlock = device->transient(sizeof(SimConstants), 16);
    if (!s.listBlock || !s.constantBlock)
        return;  // logged by the graphics layer
    std::memcpy(s.listBlock.data, s.lists.data(), s.lists.size() * 4);

    SimConstants c{};
    const scene::PreviousDepth& previous = scene::previousDepth();
    if (previous.valid)
    {
        std::memcpy(c.previousViewProjection, previous.viewProjection, sizeof(c.previousViewProjection));
        std::memcpy(c.previousClipToWorld, previous.clipToWorld, sizeof(c.previousClipToWorld));
        c.previousDepth[0] = previous.view.nearPlane;
        c.previousDepth[1] = previous.view.farPlane;
        c.previousDepth[2] = previous.view.projection[11] != 0.0f ? 1.0f : 0.0f;
    }
    c.camera[0] = view.position[0];
    c.camera[1] = view.position[1];
    c.camera[2] = view.position[2];
    c.camera[3] = view.nearPlane;
    scene::viewPlanes(view, c.planes);
    // The wind's velocity: its direction at the speed its gusts travel with it.
    const wind::Settings& w = wind::settings();
    if (w.strength > 0.0f)
    {
        c.wind[0] = std::cos(w.direction * kDegrees) * w.gustSpeed;
        c.wind[2] = std::sin(w.direction * kDegrees) * w.gustSpeed;
    }
    if (s.shade.texture)
    {
        c.shade[0] = s.shade.originX;
        c.shade[1] = s.shade.originZ;
        c.shade[2] = s.shade.spacingX != 0.0f ? 1.0f / s.shade.spacingX : 0.0f;
        c.shade[3] = s.shade.spacingZ != 0.0f ? 1.0f / s.shade.spacingZ : 0.0f;
    }
    for (uint32_t i = 0; i < kMaxPassThrough; ++i)
        c.passThrough[i / 4][i % 4] = i < s.passThrough.size() ? s.passThrough[i] : kNoHeight;
    std::memcpy(s.constantBlock.data, &c, sizeof(c));

    SimPush p = basePush(*device);
    if (previous.valid)
    {
        p.depth = previous.depth;
        p.width = previous.width;
        p.height = previous.height;
    }
    // The last frame's counts into their readback, before this frame's passes count again.
    if (s.counted)
    {
        const uint32_t slot = static_cast<uint32_t>((s.frame - 1) % kCountsRing);
        if (cmd.copy(s.countBuffer, 0, s.countReadback[slot], 0, sizeof(GpuCounts)))
            s.countFrame[slot] = s.frame - 1;
    }
    cmd.fill(s.countBuffer, 0, sizeof(GpuCounts), 0);
    s.counted = true;
    for (const Run& run : s.clearRuns)
        cmd.fill(s.poolBuffer, uint64_t(run.first) * sizeof(gpu::ParticleRecord),
                 uint64_t(run.size) * sizeof(gpu::ParticleRecord), 0);
    s.clearRuns.clear();
    p.listOffset = static_cast<uint32_t>((s.listBlock.offset + s.liveOffset) / 4);
    p.listCount = s.liveCount;
    cmd.dispatch(s.update, &p, sizeof(p), s.liveCount, 1, 1, "particle update");
    if (s.spawnCount)
    {
        p.listOffset = static_cast<uint32_t>((s.listBlock.offset + s.spawnOffset) / 4);
        p.listCount = s.spawnCount;
        cmd.dispatch(s.emit, &p, sizeof(p), s.spawnCount, 1, 1, "particle emit");
    }
    s.simulated = true;
}

gpu::ParticleFrame frame()
{
    State& s = state();
    gpu::ParticleFrame f{};
    gfx::Device* const device = bridge::device();
    if (!device || !makeBuffers())
        return f;
    f.buffers = {device->descriptor(s.poolBuffer), device->descriptor(s.instanceBuffer),
                 device->descriptor(s.emitterBuffer), device->descriptor(s.curveBuffer)};
    f.refs = {0u, s.sampler, s.shade.texture ? device->descriptor(s.shade.texture) : 0u, s.shade.channel};
    // [TEMP] BF2_REND_VK_PARTICLE_DEBUG: 1 draws every quad opaque magenta, 2 does not soften.
    // [RETIRE-WHEN: m5-close] M5.14 drops it with the other M5 debug views.
    static const uint32_t debug = [] {
        const char* env = std::getenv("BF2_REND_VK_PARTICLE_DEBUG");
        return env ? uint32_t(std::atoi(env)) : 0u;
    }();
    f.debug = {debug, 0u, 0u, 0u};
    if (s.shade.texture)
        f.shade = {s.shade.originX, s.shade.originZ, s.shade.spacingX != 0.0f ? 1.0f / s.shade.spacingX : 0.0f,
                   s.shade.spacingZ != 0.0f ? 1.0f / s.shade.spacingZ : 0.0f};
    return f;
}

void endFrame()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device)
        return;
    // The frame's counts are copied to a readback by the next frame's update, outside a pass.
    s.simulated = false;
    const Stats st = stats();
    device->addCount("particles instances", st.instances);
    device->addCount("particles ring slots", st.ringSlots);
    device->addCount("particles spawned", st.spawned);
    device->addCount("particles alive", st.alive);
    device->addCount("particles keys", st.keys);
    device->addCount("particles overlay keys", st.overlayKeys);
    device->addCount("particles mesh rows", st.meshRows);
    device->addCount("particles mesh dropped", st.meshDropped);
}

void prepare()
{
    makeBuffers();
    gpuscene::setQuadWriter(writeQuads, nullptr);
}

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gfx::Buffer* const buffers[] = {&s.poolBuffer, &s.emitterBuffer, &s.curveBuffer, &s.instanceBuffer, &s.countBuffer,
                                    &s.countReadback[0], &s.countReadback[1], &s.countReadback[2]};
    static_assert(kCountsRing == 3, "release lists the readbacks");
    for (gfx::Buffer* b : buffers)
    {
        if (device)
            device->destroy(*b);
        *b = gfx::Buffer();
    }
    for (uint64_t& f : s.countFrame)
        f = 0;
    s.update = s.emit = s.keys = s.meshRows = gfx::Pipeline();
    s.sampler = 0;
    s.ready = false;
    s.simulated = false;
    s.uploadAll = true;
    gpuscene::removeStream(s.stream);
    s.stream = gpuscene::StreamId();
    s.streamVariants.clear();
    s.meshesChanged = true;
}

Stats stats()
{
    State& s = state();
    Stats out;
    for (const EmitterSlot& e : s.emitters)
        out.emitters += e.live ? 1u : 0u;
    out.instances = static_cast<uint32_t>(s.live.size());
    out.ringSlots = s.ringSlots;
    out.spawned = s.spawned;
    out.alive = s.counts.alive;
    out.keys = s.counts.keys;
    out.overlayKeys = s.counts.overlayKeys;
    out.meshRows = s.counts.meshRows;
    out.meshDropped = s.counts.meshDropped;
    return out;
}

} // namespace particle
} // namespace rendvk
