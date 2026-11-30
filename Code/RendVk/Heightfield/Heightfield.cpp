// rend-rewrite M4.2: the heightfield (Heightfield.h).
#include "Heightfield.h"

#include "Blocks.h"
#include "../D3D9Off/Bridge.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace rendvk {
namespace heightfield {

namespace {

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("[rend-vk] heightfield: ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
    va_end(args);
}

// Shaders/heightfieldpasses.slang, NormalsPush.
struct NormalsPush
{
    uint32_t heights;
    uint32_t normals;
    uint32_t columns;
    uint32_t rows;
    float spacing[2];
    float heightScale;
    uint32_t split;
    int32_t first[2];
    int32_t last[2];
};

// Shaders/heightfieldpasses.slang, MipPush.
struct MipPush
{
    uint32_t source;
    uint32_t target;
    uint32_t sourceSize[2];
    uint32_t targetSize[2];
};

// Shaders/heightfieldpasses.slang, DebugPush.
struct DebugPush
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t table;
    uint32_t region;
    int32_t first[2];
    uint32_t window;
    float lift;
};

// Shaders/heightfieldpasses.slang, QueryPush.
struct QueryPush
{
    uint32_t table;
    uint32_t points;
    uint32_t results;
    uint32_t count;
};

// The debug view's window: samples per side around the camera, and the lines' lift above the
// ground.
constexpr uint32_t kDebugWindow = 129;
constexpr float kDebugLift = 0.15f;

struct NormalsWork
{
    uint32_t region;
    uint32_t first[2];
    uint32_t last[2];
};

struct QueryWork
{
    std::vector<float> points;
    std::function<void(const QueryResult&)> done;
};

struct State
{
    std::vector<Region> regions;
    std::vector<std::string> names;  // the regions' names, which desc.name points into
    gfx::Buffer table;
    std::vector<NormalsWork> normals;
    std::vector<QueryWork> queries;
    gfx::Pipeline normalsPipeline;
    gfx::Pipeline mipPipeline;
    gfx::Pipeline queryPipeline;
    gfx::Pipeline debugPipeline;
    bool debug = false;
    uint64_t generation = 0;
};

State& state()
{
    static State s;
    return s;
}

const char* describe(const RegionDesc& d)
{
    if (d.columns < 2 || d.rows < 2)
        return "fewer than 2 samples along x or z";
    if (!(d.spacingX > 0.0f) || !(d.spacingZ > 0.0f))
        return "a sample spacing that is not above 0";
    if (!std::isfinite(d.originX) || !std::isfinite(d.originZ) || !std::isfinite(d.heightScale) ||
        !std::isfinite(d.heightOffset))
        return "a placement or height scale that is not finite";
    if (!d.heights)
        return "no samples";
    if (d.split != Split::antiDiagonal && d.split != Split::mainDiagonal)
        return "an unknown triangle split";
    return nullptr;
}

void destroyRegions(gfx::Device* device)
{
    State& s = state();
    if (device)
    {
        for (Region& r : s.regions)
        {
            device->destroy(r.heights);
            device->destroy(r.normals);
        }
        device->destroy(s.table);
    }
    if (!s.regions.empty() || s.table)
        ++s.generation;
    s.regions.clear();
    s.names.clear();
    s.table = gfx::Buffer();
    s.normals.clear();
    s.queries.clear();
}

void runNormals(gfx::Device& device, gfx::CommandList& cmd, const NormalsWork& w)
{
    State& s = state();
    if (w.region >= s.regions.size() || !s.normalsPipeline)
        return;
    const Region& r = s.regions[w.region];
    NormalsPush push{};
    push.heights = device.descriptor(r.heights);
    push.normals = device.storageDescriptor(r.normals, 0);
    push.columns = r.desc.columns;
    push.rows = r.desc.rows;
    push.spacing[0] = r.desc.spacingX;
    push.spacing[1] = r.desc.spacingZ;
    push.heightScale = r.desc.heightScale;
    push.split = static_cast<uint32_t>(r.desc.split);
    push.first[0] = static_cast<int32_t>(w.first[0]);
    push.first[1] = static_cast<int32_t>(w.first[1]);
    push.last[0] = static_cast<int32_t>(w.last[0]);
    push.last[1] = static_cast<int32_t>(w.last[1]);
    const uint32_t width = w.last[0] - w.first[0], height = w.last[1] - w.first[1];
    cmd.dispatch(s.normalsPipeline, &push, sizeof(push), (width + 7) / 8, (height + 7) / 8, 1,
                 "heightfield normals");
}

uint32_t mipCount(uint32_t columns, uint32_t rows)
{
    uint32_t levels = 1;
    for (uint32_t size = std::max(columns, rows); size > 1; size >>= 1)
        ++levels;
    return levels;
}

// The normals' mips of region `index`, each from the one above (csNormalsMip), all of them: a
// changed rectangle reaches every level.
void runMips(gfx::Device& device, gfx::CommandList& cmd, uint32_t index)
{
    State& s = state();
    if (index >= s.regions.size() || !s.mipPipeline)
        return;
    const Region& r = s.regions[index];
    const uint32_t levels = mipCount(r.desc.columns, r.desc.rows);
    uint32_t w = r.desc.columns, h = r.desc.rows;
    for (uint32_t level = 1; level < levels; ++level)
    {
        MipPush push{};
        push.source = device.storageDescriptor(r.normals, level - 1);
        push.target = device.storageDescriptor(r.normals, level);
        push.sourceSize[0] = w;
        push.sourceSize[1] = h;
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
        push.targetSize[0] = w;
        push.targetSize[1] = h;
        cmd.dispatch(s.mipPipeline, &push, sizeof(push), (w + 7) / 8, (h + 7) / 8, 1, "heightfield normal mips");
    }
}

void runQuery(gfx::Device& device, gfx::CommandList& cmd, QueryWork& q)
{
    State& s = state();
    QueryResult result;
    const uint32_t count = static_cast<uint32_t>(q.points.size() / 2);
    result.heights.assign(count, 0.0f);
    result.regions.assign(count, -1);
    if (count == 0 || !s.table || !s.queryPipeline)
    {
        q.done(result);
        return;
    }
    gfx::BufferDesc in;
    in.size = uint64_t(count) * 8;
    in.usage = gfx::BufferUsage::storage;
    in.memory = gfx::Memory::upload;
    in.name = "heightfield query points";
    gfx::BufferDesc out = in;
    out.memory = gfx::Memory::readback;
    out.name = "heightfield query results";
    const gfx::Buffer points = device.createBuffer(in);
    const gfx::Buffer results = device.createBuffer(out);
    if (points && results)
    {
        std::memcpy(device.mapped(points), q.points.data(), in.size);
        QueryPush push{s.table ? device.descriptor(s.table) : 0u, device.descriptor(points), device.descriptor(results),
                       count};
        cmd.dispatch(s.queryPipeline, &push, sizeof(push), (count + 63) / 64, 1, 1, "heightfield query");
        if (device.finish())
        {
            const uint32_t* words = static_cast<const uint32_t*>(device.mapped(results));
            for (uint32_t i = 0; i < count; ++i)
            {
                std::memcpy(&result.heights[i], &words[i * 2], 4);
                result.regions[i] = static_cast<int32_t>(words[i * 2 + 1]);
            }
        }
        else
            logf("query: the GPU did not finish; no results");
    }
    else
        logf("query: buffers for %u points could not be made", count);
    device.destroy(points);
    device.destroy(results);
    q.done(result);
}

} // namespace

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || s.normalsPipeline)
        return;
    gfx::ComputePipelineDesc normals;
    normals.name = "heightfield normals";
    normals.module = "heightfieldpasses";
    normals.entry = "csNormals";
    s.normalsPipeline = device->createComputePipeline(normals);
    gfx::ComputePipelineDesc mips;
    mips.name = "heightfield normal mips";
    mips.module = "heightfieldpasses";
    mips.entry = "csNormalsMip";
    s.mipPipeline = device->createComputePipeline(mips);
    gfx::ComputePipelineDesc query;
    query.name = "heightfield query";
    query.module = "heightfieldpasses";
    query.entry = "csQuery";
    s.queryPipeline = device->createComputePipeline(query);
    if (const char* debug = std::getenv("BF2_REND_VK_HEIGHTFIELD_DEBUG"))
        s.debug = std::atoi(debug) != 0;
    if (s.debug)
    {
        gfx::PipelineDesc pd;
        pd.name = "heightfield debug";
        pd.module = "heightfieldpasses";
        pd.vertexEntry = "debugVs";
        pd.fragmentEntry = "debugPs";
        pd.topology = gfx::Topology::lineList;
        pd.colourCount = 1;
        pd.colourFormats[0] = scene::kColourFormat;
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = true;
        pd.depthStencil.depthWrite = false;
        pd.depthStencil.depthCompare = scene::kDepthCompare;
        s.debugPipeline = device->createPipeline(pd);
        logf("debug view on (BF2_REND_VK_HEIGHTFIELD_DEBUG): the regions' grids, %u samples around the camera",
             kDebugWindow);
    }
}

bool load(const RegionDesc* regions, uint32_t count)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    destroyRegions(device);
    if (!device)
    {
        logf("load: no device");
        return false;
    }
    for (uint32_t i = 0; i < count; ++i)
        if (const char* why = describe(regions[i]))
        {
            logf("load: region %u (%s) refused: %s", i, regions[i].name ? regions[i].name : "unnamed", why);
            return false;
        }

    std::vector<uint8_t> tableBytes(sizeof(gpu::HeightTableHeader) + count * sizeof(gpu::HeightRegion));
    gpu::HeightTableHeader header{};
    header.counts.x = count;
    std::memcpy(tableBytes.data(), &header, sizeof(header));
    s.regions.resize(count);
    s.names.resize(count);
    uint64_t bytes = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const RegionDesc& d = regions[i];
        Region& r = s.regions[i];
        s.names[i] = d.name ? d.name : "region " + std::to_string(i);
        r.desc = d;
        r.desc.heights = nullptr;
        r.desc.name = s.names[i].c_str();
        r.samples.assign(d.heights, d.heights + size_t(d.columns) * d.rows);

        gfx::TextureDesc td;
        td.format = gfx::Format::r16Unorm;
        td.width = d.columns;
        td.height = d.rows;
        td.usage = gfx::TextureUsage::sampled;
        const std::string heightsName = "heightfield heights: " + s.names[i];
        td.name = heightsName.c_str();
        r.heights = device->createTexture(td);
        td.format = gfx::Format::rg16Float;
        td.mipLevels = mipCount(d.columns, d.rows);
        td.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::storage;
        const std::string normalsName = "heightfield normals: " + s.names[i];
        td.name = normalsName.c_str();
        r.normals = device->createTexture(td);
        if (!r.heights || !r.normals || !device->upload(r.heights, 0, 0, d.heights))
        {
            logf("load: the textures of region %s could not be made", r.desc.name);  // and the layer logged why
            destroyRegions(device);
            return false;
        }
        bytes += uint64_t(d.columns) * d.rows * 2 + uint64_t(d.columns) * d.rows * 4 * 4 / 3;

        gpu::HeightRegion g{};
        g.placement = {d.originX, d.originZ, 1.0f / d.spacingX, 1.0f / d.spacingZ};
        g.scale = {d.spacingX, d.spacingZ, d.heightScale, d.heightOffset};
        g.textures = {device->descriptor(r.heights), device->descriptor(r.normals), d.columns, d.rows};
        g.params = {d.priority, static_cast<int32_t>(d.split), 0, 0};
        std::memcpy(tableBytes.data() + sizeof(header) + i * sizeof(g), &g, sizeof(g));

        s.normals.push_back(NormalsWork{i, {0, 0}, {d.columns, d.rows}});
        logf("region %s: %ux%u samples at %.3g x %.3g m from (%.1f, %.1f), heights %.6g m per unit + %.6g, "
             "priority %d, %s split",
             r.desc.name, d.columns, d.rows, d.spacingX, d.spacingZ, d.originX, d.originZ, d.heightScale, d.heightOffset,
             d.priority, d.split == Split::antiDiagonal ? "anti-diagonal" : "main-diagonal");
    }
    gfx::BufferDesc bd;
    bd.size = tableBytes.size();
    bd.usage = gfx::BufferUsage::storage;
    bd.name = "heightfield regions";
    s.table = device->createBuffer(bd);
    if (!s.table || !device->upload(s.table, 0, tableBytes.data(), tableBytes.size()))
    {
        logf("load: the region table could not be made");
        destroyRegions(device);
        return false;
    }
    ++s.generation;
    logf("%u regions loaded, %.1f MB of heights and normals", count, bytes / (1024.0 * 1024.0));
    return true;
}

void release()
{
    State& s = state();
    if (s.regions.empty() && !s.table)
        return;
    const size_t count = s.regions.size();
    destroyRegions(bridge::device());
    logf("%zu regions released", count);
}

uint32_t regionCount()
{
    return static_cast<uint32_t>(state().regions.size());
}

uint64_t generation()
{
    return state().generation;
}

const Region* region(uint32_t index)
{
    State& s = state();
    return index < s.regions.size() ? &s.regions[index] : nullptr;
}

uint32_t table()
{
    gfx::Device* const device = bridge::device();
    return device ? device->descriptor(state().table) : 0;
}

void recomputeNormals(uint32_t index, uint32_t firstColumn, uint32_t firstRow, uint32_t lastColumn, uint32_t lastRow)
{
    State& s = state();
    if (index >= s.regions.size())
        return;
    const RegionDesc& d = s.regions[index].desc;
    lastColumn = std::min(lastColumn, d.columns);
    lastRow = std::min(lastRow, d.rows);
    if (firstColumn < lastColumn && firstRow < lastRow)
        s.normals.push_back(NormalsWork{index, {firstColumn, firstRow}, {lastColumn, lastRow}});
}

void query(std::vector<float> points, std::function<void(const QueryResult&)> done)
{
    state().queries.push_back(QueryWork{std::move(points), std::move(done)});
}

void update(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || (s.normals.empty() && s.queries.empty()))
        return;
    std::vector<uint32_t> changed;
    for (const NormalsWork& w : s.normals)
    {
        runNormals(*device, cmd, w);
        if (std::find(changed.begin(), changed.end(), w.region) == changed.end())
            changed.push_back(w.region);
    }
    for (uint32_t region : changed)
        runMips(*device, cmd, region);
    s.normals.clear();
    std::vector<QueryWork> queries;
    queries.swap(s.queries);
    for (QueryWork& q : queries)
        runQuery(*device, cmd, q);
}

void drawDebug(gfx::CommandList& cmd, const scene::FrameRef& frame, const float cameraPosition[3])
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.debug || !s.debugPipeline || !device || !s.table)
        return;
    cmd.setPipeline(s.debugPipeline);
    for (uint32_t i = 0; i < s.regions.size(); ++i)
    {
        const RegionDesc& d = s.regions[i].desc;
        DebugPush push{};
        push.frameBuffer = frame.buffer;
        push.frameOffset = frame.offset;
        push.table = device->descriptor(s.table);
        push.region = i;
        const float cx = (cameraPosition[0] - d.originX) / d.spacingX;
        const float cz = (cameraPosition[2] - d.originZ) / d.spacingZ;
        push.first[0] = static_cast<int32_t>(std::floor(cx)) - static_cast<int32_t>(kDebugWindow / 2);
        push.first[1] = static_cast<int32_t>(std::floor(cz)) - static_cast<int32_t>(kDebugWindow / 2);
        push.window = kDebugWindow;
        push.lift = kDebugLift;
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(kDebugWindow * kDebugWindow * 4);
    }
}

} // namespace heightfield
} // namespace rendvk
