// rend-rewrite M5.6: the scatter (Scatter.h). Native (README, Rules).
#include "Scatter.h"

#include "../D3D9Off/Bridge.h"
#include "../Heightfield/Heightfield.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace rendvk {
namespace scatter {

namespace {

void logf(const char* format, ...)
{
    std::fputs("[rend-vk] scatter: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

// Shaders/scatter.slang, ScatterConstants and ScatterType.
struct Constants
{
    float planes[6][4];
    float camera[4];   // xyz, w: the square root of the view's zoom
    int32_t grid[4];   // x, y: the first cell along x and z; z: cells per side; w: types
    float params[4];   // x: the cell's side; y: the fade start; z: unused; w: the ground colour's scale
    float colourPlacement[4];  // origin x, z; texels per unit along x, z
    float bakedPlacement[4];
    uint32_t textures[4];  // x: the ground colour (sRGB view), y: the baked map, z: the sampler, w: channels
    uint32_t stream[4];    // x: the instance table, y: the first row, z: the capacity, w: the count's buffer
    uint32_t more[4];      // x: the count's offset, y: the statistics buffer, z: the height table, w: unused
};
static_assert(sizeof(Constants) == 224, "Constants matches scatter.slang");

struct GpuType
{
    uint32_t ids[4];   // x: mesh, y: variant, z: the density map (2D), w: candidates per cell
    float layer[4];    // the density map's origin x, z; texels per unit along x, z
    float shape[4];    // x: the keep probability at density 1; y, z: the scale range; w: normal align
    float rules[4];    // x, y: the slope range; z: the ground tint; w: the radius at scale 1
    float range[4];    // x: the range, metres; y, z, w: unused
};
static_assert(sizeof(GpuType) == 80, "GpuType matches scatter.slang");

struct Push
{
    uint32_t constantsBuffer;
    uint32_t constantsOffset;
};

constexpr uint32_t kStatsRing = 3;

struct Layer
{
    uint32_t generation = 0;  // odd while alive
    Map density;
    float peakCoverage = 1.0f;
    std::vector<Type> types;
    std::string name;
};

struct State
{
    std::vector<Layer> layers;
    Ground ground;
    Settings settings;
    gpuscene::StreamId stream;
    std::vector<gpuscene::StreamVariant> variants;  // the stream's
    gfx::Pipeline pipeline;
    gfx::Buffer statsBuffer;  // written, overflow
    gfx::Buffer readback[kStatsRing];
    uint64_t readbackFrame[kStatsRing] = {};
    uint32_t written = 0;
    uint32_t overflow = 0;
    uint32_t rows = 0;
    bool streamDirty = false;  // the layers or the bound changed since the stream was made
    bool loggedCapped = false;
};

State& state()
{
    static State s;
    return s;
}

bool alive(uint32_t generation)
{
    return (generation & 1u) != 0;
}

float typeRange(const Type& t, const Settings& settings)
{
    return (t.range > 0.0f ? t.range : settings.range) * settings.rangeScale;
}

float typeDensity(const Type& t, const Settings& settings)
{
    return t.density * settings.densityScale;
}

void writeStream(gfx::CommandList& cmd, const gpuscene::StreamTarget& target, void* user);

bool sameVariants(const std::vector<gpuscene::StreamVariant>& a, const std::vector<gpuscene::StreamVariant>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].mesh.index != b[i].mesh.index || a[i].mesh.generation != b[i].mesh.generation ||
            a[i].variant != b[i].variant)
            return false;
    return true;
}

// Makes the stream again for the live layers' types, if its variants changed or it needs more rows
// (update): it keeps the rows it has while the bound shrinks, so a quality setting going down and up
// again does not grow the instance table, and goes with the last layer.
void rebuildStream()
{
    State& s = state();
    std::vector<gpuscene::StreamVariant> variants;
    double rows = 0.0;
    for (const Layer& layer : s.layers)
    {
        if (!alive(layer.generation))
            continue;
        for (const Type& t : layer.types)
        {
            const float range = typeRange(t, s.settings);
            rows += double(typeDensity(t, s.settings)) * double(layer.peakCoverage) * 2.0 * 3.14159265 *
                    double(range) * double(range);
            bool listed = false;
            for (const gpuscene::StreamVariant& v : variants)
                listed = listed || (v.mesh.index == t.mesh.index && v.mesh.generation == t.mesh.generation &&
                                    v.variant == t.variant);
            if (!listed)
                variants.push_back(gpuscene::StreamVariant{t.mesh, t.variant});
        }
    }
    const uint32_t needed = static_cast<uint32_t>(std::min<double>(std::ceil(rows), kMaxRows));
    if (s.stream && !variants.empty() && needed <= s.rows && sameVariants(variants, s.variants))
        return;
    if (s.stream)
    {
        gpuscene::removeStream(s.stream);
        s.stream = gpuscene::StreamId();
    }
    s.variants = variants;
    s.rows = 0;
    if (variants.empty() || rows < 1.0)
        return;
    s.rows = needed;
    if (rows > kMaxRows)
        logf("the types' bound of %.0f plants in reach is past the stream's %u rows; the farthest may be left out",
             rows, kMaxRows);
    gpuscene::StreamDesc desc;
    desc.variants = variants.data();
    desc.variantCount = static_cast<uint32_t>(variants.size());
    desc.capacity = s.rows;
    desc.writer = &writeStream;
    desc.name = "scatter";
    s.stream = gpuscene::addStream(desc);
}

bool sameMap(const Map& a, const Map& b)
{
    return a.texture.index == b.texture.index && a.texture.generation == b.texture.generation &&
           a.originX == b.originX && a.originZ == b.originZ && a.spacingX == b.spacingX && a.spacingZ == b.spacingZ;
}

void placement(const Map& m, float out[4])
{
    out[0] = m.originX;
    out[1] = m.originZ;
    out[2] = m.spacingX > 0.0f ? 1.0f / m.spacingX : 0.0f;
    out[3] = m.spacingZ > 0.0f ? 1.0f / m.spacingZ : 0.0f;
}

// The stream's writer, from the scene's culling (gpuscene::cull): one dispatch over the cells in
// reach and the types.
void writeStream(gfx::CommandList& cmd, const gpuscene::StreamTarget& target, void*)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device)
        return;

    // The counts of the frame that last used this readback, which the GPU has finished.
    const uint32_t ring = static_cast<uint32_t>(target.frame % kStatsRing);
    if (s.readbackFrame[ring])
    {
        if (const void* mapped = device->mapped(s.readback[ring]))
        {
            uint32_t counts[2];
            std::memcpy(counts, mapped, sizeof(counts));
            s.written = counts[0];
            s.overflow = counts[1];
        }
        s.readbackFrame[ring] = 0;
    }
    if (!s.settings.enabled)
    {
        s.written = 0;
        s.overflow = 0;
        return;
    }

    std::vector<GpuType> types;
    float reach = 0.0f;
    for (const Layer& layer : s.layers)
    {
        if (!alive(layer.generation))
            continue;
        const uint32_t densityTexture = device->descriptor(layer.density.texture);
        for (const Type& t : layer.types)
        {
            const float density = typeDensity(t, s.settings);
            const float perCell = density * kCellSize * kCellSize;
            if (perCell <= 0.0f || !densityTexture)
                continue;
            GpuType g{};
            g.ids[0] = t.mesh.index;
            g.ids[1] = t.variant;
            g.ids[2] = densityTexture;
            g.ids[3] = std::min<uint32_t>(kMaxCandidates, static_cast<uint32_t>(std::ceil(perCell)));
            if (perCell > kMaxCandidates && !s.loggedCapped)
            {
                s.loggedCapped = true;
                logf("a type of layer %s wants %.0f candidates a cell; capped at %u (logged once)", layer.name.c_str(),
                     perCell, kMaxCandidates);
            }
            placement(layer.density, g.layer);
            g.shape[0] = std::min(perCell / float(g.ids[3]), 1.0f);
            g.shape[1] = t.scale[0];
            g.shape[2] = t.scale[1];
            g.shape[3] = t.normalAlign;
            g.rules[0] = t.slope[0];
            g.rules[1] = t.slope[1];
            g.rules[2] = t.groundTint;
            g.rules[3] = t.radius;
            g.range[0] = typeRange(t, s.settings);
            reach = std::max(reach, g.range[0]);
            types.push_back(g);
        }
    }
    if (types.empty() || reach <= 0.0f)
        return;

    if (!s.pipeline)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "scatter";
        cd.name = "scatter";
        s.pipeline = device->createComputePipeline(cd);
        if (!s.pipeline)
            return;  // logged by the graphics layer; the count stays 0
    }
    if (!s.statsBuffer)
    {
        gfx::BufferDesc bd;
        bd.size = 16;
        bd.usage = gfx::BufferUsage::storage;
        bd.memory = gfx::Memory::gpu;
        bd.name = "scatter statistics";
        s.statsBuffer = device->createBuffer(bd);
        if (!s.statsBuffer)
            return;
    }
    if (!s.readback[ring])
    {
        gfx::BufferDesc bd;
        bd.size = 16;
        bd.memory = gfx::Memory::readback;
        bd.name = "scatter statistics readback";
        s.readback[ring] = device->createBuffer(bd);
    }

    const scene::View& view = scene::view();
    const float zoomRoot = std::sqrt(std::max(view.zoom, 1.0f));
    const float extent = reach * zoomRoot;
    Constants c{};
    scene::viewPlanes(view, c.planes);
    c.camera[0] = view.position[0];
    c.camera[1] = view.position[1];
    c.camera[2] = view.position[2];
    c.camera[3] = zoomRoot;
    c.grid[0] = static_cast<int32_t>(std::floor((view.position[0] - extent) / kCellSize));
    c.grid[1] = static_cast<int32_t>(std::floor((view.position[2] - extent) / kCellSize));
    c.grid[2] = static_cast<int32_t>(std::ceil(2.0f * extent / kCellSize)) + 1;
    c.grid[3] = static_cast<int32_t>(types.size());
    c.params[0] = kCellSize;
    c.params[1] = s.settings.fadeStart;
    c.params[3] = s.ground.colourScale;
    placement(s.ground.colour, c.colourPlacement);
    placement(s.ground.baked, c.bakedPlacement);
    c.textures[0] = s.ground.colour.texture ? device->descriptor(s.ground.colour.texture, gfx::TextureView::srgb) : 0u;
    c.textures[1] = s.ground.baked.texture ? device->descriptor(s.ground.baked.texture) : 0u;
    gfx::SamplerDesc clamp;
    clamp.addressU = clamp.addressV = clamp.addressW = gfx::AddressMode::clamp;
    clamp.mipFilter = gfx::MipFilter::none;
    c.textures[2] = device->sampler(clamp);
    c.textures[3] = uint32_t(s.ground.sunChannel) | (uint32_t(s.ground.skyChannel) << 8);
    c.stream[0] = target.instanceBuffer;
    c.stream[1] = target.firstRow;
    c.stream[2] = target.capacity;
    c.stream[3] = target.countBuffer;
    c.more[0] = target.countOffset;
    c.more[1] = device->descriptor(s.statsBuffer);
    c.more[2] = heightfield::table();

    const uint64_t bytes = sizeof(Constants) + types.size() * sizeof(GpuType);
    const gfx::TransientAllocation block = device->transient(bytes, 16);
    if (!block)
        return;  // logged by the graphics layer
    std::memcpy(block.data, &c, sizeof(c));
    std::memcpy(static_cast<char*>(block.data) + sizeof(c), types.data(), types.size() * sizeof(GpuType));
    const Push push{device->descriptor(block.buffer), static_cast<uint32_t>(block.offset)};

    cmd.fill(s.statsBuffer, 0, 16, 0);
    const uint32_t cells = static_cast<uint32_t>(c.grid[2]) * static_cast<uint32_t>(c.grid[2]);
    cmd.dispatch(s.pipeline, &push, sizeof(push), (cells + 63) / 64, static_cast<uint32_t>(types.size()), 1, "scatter");
    if (s.readback[ring] && cmd.copy(s.statsBuffer, 0, s.readback[ring], 0, 16))
        s.readbackFrame[ring] = target.frame ? target.frame : 1;
}

} // anonymous namespace

LayerId addLayer(const LayerDesc& desc)
{
    State& s = state();
    const char* const name = desc.name ? desc.name : "(unnamed)";
    const char* why = !desc.density.texture ? "no density map" : !desc.types || !desc.typeCount ? "no types" : nullptr;
    for (uint32_t i = 0; !why && i < desc.typeCount; ++i)
        if (!gpuscene::alive(desc.types[i].mesh))
            why = "a type of a stale mesh";
    if (why)
    {
        logf("layer %s not added: %s", name, why);
        return LayerId();
    }
    uint32_t index = 0;
    while (index < s.layers.size() && alive(s.layers[index].generation))
        ++index;
    if (index == s.layers.size())
        s.layers.emplace_back();
    Layer& layer = s.layers[index];
    layer.generation += 1;
    layer.density = desc.density;
    layer.peakCoverage = std::min(std::max(desc.peakCoverage, 0.0f), 1.0f);
    layer.types.assign(desc.types, desc.types + desc.typeCount);
    layer.name = name;
    s.streamDirty = true;
    logf("layer %s: %u types, peak coverage %.2f", name, desc.typeCount, layer.peakCoverage);
    return LayerId{index, layer.generation};
}

void removeLayer(LayerId id)
{
    State& s = state();
    if (!id || id.index >= s.layers.size() || s.layers[id.index].generation != id.generation)
        return;
    Layer& layer = s.layers[id.index];
    logf("layer %s removed", layer.name.c_str());
    layer.generation += 1;
    layer.types.clear();
    layer.density = Map();
    layer.name.clear();
    s.streamDirty = true;
}

void setGround(const Ground& ground)
{
    State& s = state();
    if (sameMap(s.ground.colour, ground.colour) && sameMap(s.ground.baked, ground.baked) &&
        s.ground.colourScale == ground.colourScale && s.ground.sunChannel == ground.sunChannel &&
        s.ground.skyChannel == ground.skyChannel)
        return;
    s.ground = ground;
}

void setSettings(const Settings& settings)
{
    State& s = state();
    const bool bound = settings.range != s.settings.range || settings.rangeScale != s.settings.rangeScale ||
                       settings.densityScale != s.settings.densityScale;
    s.settings = settings;
    if (bound)
        s.streamDirty = true;
}

Settings settings()
{
    return state().settings;
}

Stats stats()
{
    const State& s = state();
    Stats r;
    for (const Layer& layer : s.layers)
        if (alive(layer.generation))
        {
            ++r.layers;
            r.types += static_cast<uint32_t>(layer.types.size());
        }
    r.rows = s.rows;
    r.written = s.written;
    r.overflow = s.overflow;
    return r;
}

void update()
{
    State& s = state();
    if (!s.streamDirty)
        return;
    s.streamDirty = false;
    rebuildStream();
}

void endFrame()
{
    gfx::Device* const device = bridge::device();
    if (!device || !state().stream)
        return;
    const Stats st = stats();
    device->addCount("scatter rows", st.rows);
    device->addCount("scatter written", st.written);
    device->addCount("scatter overflow", st.overflow);
}

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (device)
    {
        device->destroy(s.statsBuffer);
        for (gfx::Buffer& b : s.readback)
            device->destroy(b);
    }
    s.statsBuffer = gfx::Buffer();
    for (uint32_t i = 0; i < kStatsRing; ++i)
    {
        s.readback[i] = gfx::Buffer();
        s.readbackFrame[i] = 0;
    }
    s.pipeline = gfx::Pipeline();
}

} // namespace scatter
} // namespace rendvk
