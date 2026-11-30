// rend-rewrite M4.4: the ground's quadtree and its selection per view (Ground.h).
#include "Ground.h"

#include "Blocks.h"
#include "../D3D9Off/Bridge.h"
#include "../Heightfield/Heightfield.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace rendvk {
namespace ground {

namespace {

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("[rend-vk] ground: ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
    va_end(args);
}

// Shaders/groundpasses.slang, SelectPush.
struct SelectPush
{
    uint32_t viewBuffer;  // GroundView, from byte viewOffset
    uint32_t viewOffset;
    uint32_t nodes;
    uint32_t list;
};

// Shaders/groundpasses.slang, DebugPush.
struct DebugPush
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t table;  // the heightfield's region table
    uint32_t nodes;
    uint32_t list;
    uint32_t capacity;
    uint32_t quarter;  // 1 to draw the quarters, 0 the full nodes
    float lift;
};

// The debug view: segments per side of a node's outline, and its lift above the ground.
constexpr uint32_t kDebugSegments = 8;
constexpr float kDebugLift = 0.5f;
constexpr uint32_t kDebugVertices = 4 * kDebugSegments * 2;

// The node lists' headers (and, when checking, their items) are copied into one of these readback
// buffers each frame and read when it comes round again: at least the device's frames in flight.
constexpr uint32_t kRing = 3;
// The check logs at most this many mismatched frames in detail.
constexpr uint32_t kCheckDetails = 8;

using gpu::GroundNode;
using gpu::GroundView;

struct ViewState
{
    gfx::Buffer list;
    gfx::Buffer readback[kRing];
    uint64_t frame[kRing] = {};      // the frame each readback holds; 0 for none
    GroundView constants[kRing] = {}; // the view it was selected for, for the check
};

struct Counts
{
    uint32_t full = 0;
    uint32_t quarters = 0;
    uint32_t dropped = 0;
    uint32_t visible = 0;
};

struct State
{
    std::vector<GroundNode> nodes;
    gfx::Buffer table;
    uint32_t levels = 0;
    uint64_t generation = ~uint64_t(0);
    ViewState views[static_cast<uint32_t>(ViewSlot::count)];
    gfx::Pipeline selectPipeline;
    gfx::Pipeline debugPipeline;
    bool check = false;
    bool debug = false;
    uint64_t frame = 0;
    Counts last;
    bool firstLogged = false;
    // The check's totals.
    uint64_t checkedFrames = 0;
    uint64_t mismatchedFrames = 0;
    uint64_t mismatchedItems = 0;
    uint64_t excusedItems = 0;
    uint64_t checkedItems = 0;
};

State& state()
{
    static State s;
    return s;
}

uint32_t listBytes(uint32_t capacity)
{
    return gpu::kGroundListItems + 2 * capacity * gpu::kGroundItemBytes;
}

// ---- The tree ----

struct RegionRect
{
    float x0, z0, x1, z1;  // the region's rectangle, edges included
    float spacing;         // the larger of its spacings
    int32_t priority;
    const heightfield::Region* region;
};

std::vector<RegionRect> regionRects()
{
    std::vector<RegionRect> rects;
    for (uint32_t i = 0; i < heightfield::regionCount(); ++i)
    {
        const heightfield::Region* r = heightfield::region(i);
        const heightfield::RegionDesc& d = r->desc;
        RegionRect rr;
        rr.x0 = d.originX;
        rr.z0 = d.originZ;
        rr.x1 = d.originX + float(d.columns - 1) * d.spacingX;
        rr.z1 = d.originZ + float(d.rows - 1) * d.spacingZ;
        rr.spacing = std::max(d.spacingX, d.spacingZ);
        rr.priority = d.priority;
        rr.region = r;
        rects.push_back(rr);
    }
    return rects;
}

// The lowest and highest sample of region `r` within the rectangle, widened by one sample on each
// side, so that the ground between the samples, however it is interpolated, lies inside.
void sampleRange(const RegionRect& r, float x0, float z0, float x1, float z1, float& low, float& high)
{
    const heightfield::RegionDesc& d = r.region->desc;
    const auto clampIndex = [](float v, uint32_t n) {
        return static_cast<uint32_t>(std::min(std::max(v, 0.0f), float(n - 1)));
    };
    const uint32_t c0 = clampIndex(std::floor((x0 - d.originX) / d.spacingX) - 1.0f, d.columns);
    const uint32_t c1 = clampIndex(std::ceil((x1 - d.originX) / d.spacingX) + 1.0f, d.columns);
    const uint32_t r0 = clampIndex(std::floor((z0 - d.originZ) / d.spacingZ) - 1.0f, d.rows);
    const uint32_t r1 = clampIndex(std::ceil((z1 - d.originZ) / d.spacingZ) + 1.0f, d.rows);
    uint16_t lo = 0xFFFF, hi = 0;
    const uint16_t* samples = r.region->samples.data();
    for (uint32_t row = r0; row <= r1; ++row)
    {
        const uint16_t* line = samples + size_t(row) * d.columns;
        for (uint32_t c = c0; c <= c1; ++c)
        {
            lo = std::min(lo, line[c]);
            hi = std::max(hi, line[c]);
        }
    }
    low = std::min(low, lo / 65535.0f * d.heightScale + d.heightOffset);
    high = std::max(high, hi / 65535.0f * d.heightScale + d.heightOffset);
}

// Adds a node for the square at (x0, z0) of side `size` if it overlaps a region, and returns its
// index, or kGroundNoNode.
uint32_t addNode(std::vector<GroundNode>& nodes, const std::vector<RegionRect>& rects, float tolerance, uint32_t level,
                 float x0, float z0, float size, uint32_t parent)
{
    const float x1 = x0 + size, z1 = z0 + size;
    int32_t covering = -1;
    float finest = std::numeric_limits<float>::infinity();
    for (size_t i = 0; i < rects.size(); ++i)
    {
        const RegionRect& r = rects[i];
        if (std::min(x1, r.x1) - std::max(x0, r.x0) <= tolerance || std::min(z1, r.z1) - std::max(z0, r.z0) <= tolerance)
            continue;  // no area in common
        finest = std::min(finest, r.spacing);
        const bool covers = r.x0 <= x0 + tolerance && r.x1 >= x1 - tolerance && r.z0 <= z0 + tolerance &&
                            r.z1 >= z1 - tolerance;
        if (covers && (covering < 0 || r.priority > rects[covering].priority))
            covering = static_cast<int32_t>(i);
    }
    if (!std::isfinite(finest))
        return gpu::kGroundNoNode;

    // The height range of what the node draws: the samples of its region and of every region at
    // least as fine that touches it (the finer side's heights where regions meet, M4.5's edge rule);
    // a node without a region has no ground of its own, only its children's.
    float low = std::numeric_limits<float>::infinity(), high = -low;
    if (covering >= 0)
        for (const RegionRect& r : rects)
            if (std::min(x1, r.x1) - std::max(x0, r.x0) >= -tolerance &&
                std::min(z1, r.z1) - std::max(z0, r.z0) >= -tolerance && r.priority >= rects[covering].priority)
                sampleRange(r, x0, z0, x1, z1, low, high);

    const float spacing = size / float(kGridSquares);
    GroundNode n{};
    n.rect = {x0, z0, size, spacing};
    n.heights = {low, high, 0.0f, 0.0f};
    n.links.x = parent;
    n.links.y = level;
    n.links.z = covering >= 0 ? static_cast<uint32_t>(covering) : gpu::kGroundNoRegion;
    n.links.w = (level + 1 < gpu::kGroundMaxLevels && spacing > finest * (1.0f + 1e-4f)) ? gpu::kGroundNodeSplits : 0u;
    nodes.push_back(n);
    return static_cast<uint32_t>(nodes.size() - 1);
}

void destroyTree(gfx::Device* device)
{
    State& s = state();
    if (device)
    {
        device->destroy(s.table);
        for (ViewState& v : s.views)
        {
            device->destroy(v.list);
            for (gfx::Buffer& b : v.readback)
                device->destroy(b);
        }
    }
    s.table = gfx::Buffer();
    for (ViewState& v : s.views)
        v = ViewState();
    s.nodes.clear();
    s.levels = 0;
    s.firstLogged = false;
}

void build(gfx::Device& device)
{
    State& s = state();
    const bool had = !s.nodes.empty();
    destroyTree(&device);
    const std::vector<RegionRect> rects = regionRects();
    if (rects.empty())
    {
        if (had)
            logf("tree released");
        return;
    }
    const auto start = std::chrono::steady_clock::now();

    // The leaf: the finest region's spacing times the grid. The domain: every region's rectangle.
    float finest = std::numeric_limits<float>::infinity();
    float dx0 = finest, dz0 = finest, dx1 = -finest, dz1 = -finest;
    for (const RegionRect& r : rects)
    {
        finest = std::min(finest, r.spacing);
        dx0 = std::min(dx0, r.x0);
        dz0 = std::min(dz0, r.z0);
        dx1 = std::max(dx1, r.x1);
        dz1 = std::max(dz1, r.z1);
    }
    const float leaf = finest * float(kGridSquares);
    const float width = dx1 - dx0, depth = dz1 - dz0;
    const float tolerance = leaf * 1e-3f;

    // The roots: the largest power-of-two multiple of the leaf that tiles the domain exactly, or
    // failing that the largest no wider than it, the grid then reaching past the domain.
    const auto tiles = [tolerance](float extent, float size) {
        const float n = std::round(extent / size);
        return n >= 1.0f && std::fabs(extent - n * size) <= tolerance;
    };
    uint32_t top = 0;
    bool exact = false;
    for (uint32_t k = gpu::kGroundMaxLevels; k-- > 0;)
    {
        const float size = leaf * float(1u << k);
        if (tiles(width, size) && tiles(depth, size))
        {
            top = k;
            exact = true;
            break;
        }
    }
    if (!exact)
        for (uint32_t k = gpu::kGroundMaxLevels; k-- > 0;)
            if (leaf * float(1u << k) <= std::min(width, depth) + tolerance || k == 0)
            {
                top = k;
                break;
            }
    const float rootSize = leaf * float(1u << top);
    const uint32_t columns = std::max(1u, static_cast<uint32_t>(std::ceil(width / rootSize - 1e-3f)));
    const uint32_t rows = std::max(1u, static_cast<uint32_t>(std::ceil(depth / rootSize - 1e-3f)));

    // Region edges off the leaves' boundaries cannot meet node edges (decision 4): logged.
    uint32_t misaligned = 0;
    const auto onBoundary = [&](float v, float origin) {
        const float n = (v - origin) / leaf;
        return std::fabs(n - std::round(n)) * leaf <= tolerance;
    };
    for (const RegionRect& r : rects)
        if (!onBoundary(r.x0, dx0) || !onBoundary(r.x1, dx0) || !onBoundary(r.z0, dz0) || !onBoundary(r.z1, dz0))
        {
            ++misaligned;
            logf("region %s: its edges are not on node boundaries (leaf %.4g m); the ground may crack there",
                 r.region->desc.name, leaf);
        }

    for (uint32_t j = 0; j < rows; ++j)
        for (uint32_t i = 0; i < columns; ++i)
            addNode(s.nodes, rects, tolerance, 0, dx0 + float(i) * rootSize, dz0 + float(j) * rootSize, rootSize,
                    gpu::kGroundNoNode);
    const uint32_t roots = static_cast<uint32_t>(s.nodes.size());
    for (size_t n = 0; n < s.nodes.size(); ++n)
    {
        if (!(s.nodes[n].links.w & gpu::kGroundNodeSplits))
            continue;
        const GroundNode parent = s.nodes[n];
        const float half = parent.rect.z * 0.5f;
        for (uint32_t c = 0; c < 4; ++c)
            addNode(s.nodes, rects, tolerance, parent.links.y + 1, parent.rect.x + half * float(c & 1),
                    parent.rect.y + half * float(c >> 1), half, static_cast<uint32_t>(n));
    }
    // Each subtree's height range: its own and its children's (children come after their parents).
    for (size_t n = s.nodes.size(); n-- > roots;)
    {
        const GroundNode& child = s.nodes[n];
        GroundNode& parent = s.nodes[child.links.x];
        parent.heights.x = std::min(parent.heights.x, child.heights.x);
        parent.heights.y = std::max(parent.heights.y, child.heights.y);
    }
    uint32_t uncovered = 0;
    for (GroundNode& n : s.nodes)
    {
        s.levels = std::max(s.levels, n.links.y + 1);
        if (n.links.z == gpu::kGroundNoRegion)
            ++uncovered;
        if (!std::isfinite(n.heights.x))
            n.heights.x = n.heights.y = 0.0f;  // no ground anywhere below it
    }

    gfx::BufferDesc bd;
    bd.size = s.nodes.size() * sizeof(GroundNode);
    bd.usage = gfx::BufferUsage::storage;
    bd.name = "ground nodes";
    s.table = device.createBuffer(bd);
    if (!s.table || !device.upload(s.table, 0, s.nodes.data(), bd.size))
    {
        logf("the node table could not be made; no ground is selected");
        destroyTree(&device);
        return;
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    logf("tree: %ux%u roots of %.4g m from (%.1f, %.1f)%s, %u levels down to %.4g m spacing, %zu nodes (%u without a "
         "region), %u misaligned regions, built in %.1f ms",
         columns, rows, rootSize, dx0, dz0, exact ? "" : " (past the domain)", s.levels, finest, s.nodes.size(),
         uncovered, misaligned, ms);
}

// ---- The selection (csSelect's rules, for the ranges and the CPU check) ----

// The levels' ranges, morph distances and spacings for a view.
void levelRanges(const scene::View& view, GroundView& g)
{
    State& s = state();
    bool perspective = true;
    const float scale = scene::pixelScale(view, &perspective);
    const uint32_t finestLevel = s.levels - 1;
    const float rootSize = s.nodes.front().rect.z;
    const float finestSize = rootSize / float(1u << finestLevel);
    const float finestSpacing = finestSize / float(kGridSquares);
    float range = kRangeToSize * finestSize;
    if (perspective && scale > 0.0f)
        range = std::max(range, finestSpacing * scale / kSquarePixels);
    for (uint32_t l = finestLevel + 1; l-- > 0;)
    {
        const float finer = l == finestLevel ? 0.0f : g.levels[l + 1].x;
        g.levels[l].x = range;
        g.levels[l].y = finer + (range - finer) * kMorphStart;
        g.levels[l].z = range;
        g.levels[l].w = rootSize / float(1u << l) / float(kGridSquares);
        range *= 2.0f;
    }
}

// The squared distance from the viewer to the node's box.
float distanceSquared(const GroundView& g, const GroundNode& n)
{
    const float lo[3] = {n.rect.x, n.heights.x, n.rect.y};
    const float hi[3] = {n.rect.x + n.rect.z, n.heights.y, n.rect.y + n.rect.z};
    const float p[3] = {g.camera.x, g.camera.y, g.camera.z};
    float d = 0.0f;
    for (int i = 0; i < 3; ++i)
    {
        const float e = std::max(std::max(lo[i] - p[i], 0.0f), p[i] - hi[i]);
        d += e * e;
    }
    return d;
}

// What the CPU's selection says of one node, and whether any of its tests came close enough to
// its threshold for the GPU's rounding to decide it the other way.
struct Verdict
{
    bool inside = false;   // in the view
    bool splits = false;   // splits (when it is reached)
    bool inRange = false;  // nearer than its own level's range
    bool loose = false;
};

Verdict judge(const GroundView& g, const GroundNode& n)
{
    Verdict v;
    const float centre[3] = {n.rect.x + n.rect.z * 0.5f, (n.heights.x + n.heights.y) * 0.5f, n.rect.y + n.rect.z * 0.5f};
    const float reach[3] = {n.rect.z * 0.5f, (n.heights.y - n.heights.x) * 0.5f, n.rect.z * 0.5f};
    v.inside = true;
    for (int k = 0; k < 6; ++k)
    {
        const gpu::float4& p = g.planes[k];
        const float along = p.x * centre[0] + p.y * centre[1] + p.z * centre[2];
        const float spread = std::fabs(p.x) * reach[0] + std::fabs(p.y) * reach[1] + std::fabs(p.z) * reach[2];
        const float value = along + p.w + spread;
        if (std::fabs(value) <= 1e-4f * (std::fabs(along) + std::fabs(p.w) + spread) + 1e-6f)
            v.loose = true;
        if (value < 0.0f)
            v.inside = false;
    }
    const float d = distanceSquared(g, n);
    const auto nearer = [&](float range) {
        const float r = range * range;
        if (std::fabs(d - r) <= 1e-4f * r)
            v.loose = true;
        return d < r;
    };
    const uint32_t level = n.links.y;
    v.inRange = nearer(g.levels[level].x);
    v.splits = (n.links.w & gpu::kGroundNodeSplits) != 0 &&
               (n.links.z == gpu::kGroundNoRegion || nearer(g.levels[level + 1].x));
    return v;
}

// The items csSelect writes for the view, as (node << 32 | level word), and for each node whether a
// test on its own path from the root was loose.
void cpuSelect(const GroundView& g, std::vector<uint64_t>& items, std::vector<uint8_t>& loose)
{
    const std::vector<GroundNode>& nodes = state().nodes;
    items.clear();
    loose.assign(nodes.size(), 0);
    std::vector<uint8_t> reached(nodes.size(), 0);  // every ancestor splits
    std::vector<Verdict> verdicts(nodes.size());
    for (uint32_t i = 0; i < nodes.size(); ++i)
    {
        const GroundNode& n = nodes[i];
        const Verdict v = verdicts[i] = judge(g, n);
        const bool root = n.links.x == gpu::kGroundNoNode;
        loose[i] = v.loose || (!root && loose[n.links.x]);
        reached[i] = root || (reached[n.links.x] && verdicts[n.links.x].splits);
        if (!reached[i] || !v.inside || n.links.z == gpu::kGroundNoRegion)
            continue;
        const uint32_t level = n.links.y;
        if (!root && !v.inRange)
            items.push_back(uint64_t(i) << 32 | ((level - 1) | gpu::kGroundItemQuarter));
        else if (!v.splits)
            items.push_back(uint64_t(i) << 32 | level);
    }
    std::sort(items.begin(), items.end());
}

// Compares the GPU's node list, read back, with the CPU's selection for the same view.
void checkList(const GroundView& g, const uint8_t* bytes, uint64_t frame)
{
    State& s = state();
    const uint32_t capacity = static_cast<uint32_t>(s.nodes.size());
    uint32_t full = 0, quarters = 0;
    std::memcpy(&full, bytes + gpu::kGroundListFullArgs + 4, 4);
    std::memcpy(&quarters, bytes + gpu::kGroundListQuarterArgs + 4, 4);
    full = std::min(full, capacity);
    quarters = std::min(quarters, capacity);
    std::vector<uint64_t> gpuItems;
    gpuItems.reserve(full + quarters);
    const uint8_t* items = bytes + gpu::kGroundListItems;
    const auto take = [&](const uint8_t* at, uint32_t count) {
        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t word[2];
            std::memcpy(word, at + i * gpu::kGroundItemBytes, 8);
            gpuItems.push_back(uint64_t(word[0]) << 32 | word[1]);
        }
    };
    take(items, full);
    take(items + capacity * gpu::kGroundItemBytes, quarters);
    std::sort(gpuItems.begin(), gpuItems.end());

    std::vector<uint64_t> cpuItems;
    std::vector<uint8_t> loose;
    cpuSelect(g, cpuItems, loose);
    std::vector<uint64_t> differ;
    std::set_symmetric_difference(gpuItems.begin(), gpuItems.end(), cpuItems.begin(), cpuItems.end(),
                                  std::back_inserter(differ));
    uint32_t mismatched = 0, excused = 0;
    for (uint64_t item : differ)
    {
        const uint32_t node = static_cast<uint32_t>(item >> 32);
        if (node < loose.size() && loose[node])
            ++excused;
        else
            ++mismatched;
    }
    ++s.checkedFrames;
    s.checkedItems += cpuItems.size();
    s.excusedItems += excused;
    if (mismatched)
    {
        ++s.mismatchedFrames;
        s.mismatchedItems += mismatched;
        if (s.mismatchedFrames <= kCheckDetails)
            logf("check: frame %llu: %u items differ (GPU %zu, CPU %zu), %u near a threshold",
                 static_cast<unsigned long long>(frame), mismatched, gpuItems.size(), cpuItems.size(), excused);
    }
    if (s.checkedFrames % 600 == 0)
        logf("check: %llu frames, %llu items, %llu mismatched in %llu frames, %llu near a threshold",
             static_cast<unsigned long long>(s.checkedFrames), static_cast<unsigned long long>(s.checkedItems),
             static_cast<unsigned long long>(s.mismatchedItems), static_cast<unsigned long long>(s.mismatchedFrames),
             static_cast<unsigned long long>(s.excusedItems));
}

void select(gfx::Device& device, gfx::CommandList& cmd, const scene::View& view, ViewSlot slot)
{
    State& s = state();
    ViewState& v = s.views[static_cast<uint32_t>(slot)];
    const uint32_t capacity = static_cast<uint32_t>(s.nodes.size());
    const uint32_t readBytes = s.check ? listBytes(capacity) : gpu::kGroundListItems;

    // The list of the frame that last used this readback buffer, which the GPU has finished.
    const uint32_t ring = static_cast<uint32_t>(s.frame % kRing);
    if (v.frame[ring])
    {
        if (const uint8_t* bytes = static_cast<const uint8_t*>(device.mapped(v.readback[ring])))
        {
            if (slot == ViewSlot::main)
            {
                std::memcpy(&s.last.full, bytes + gpu::kGroundListFullArgs + 4, 4);
                std::memcpy(&s.last.quarters, bytes + gpu::kGroundListQuarterArgs + 4, 4);
                std::memcpy(&s.last.dropped, bytes + gpu::kGroundListDropped, 4);
                std::memcpy(&s.last.visible, bytes + gpu::kGroundListVisible, 4);
                if (!s.firstLogged)
                {
                    s.firstLogged = true;
                    logf("first selection: %u full nodes, %u quarters, %u nodes in view, %u dropped", s.last.full,
                         s.last.quarters, s.last.visible, s.last.dropped);
                }
            }
            if (s.check)
                checkList(v.constants[ring], bytes, v.frame[ring]);
        }
        v.frame[ring] = 0;
    }

    if (!v.list)
    {
        gfx::BufferDesc bd;
        bd.size = listBytes(capacity);
        bd.usage = gfx::BufferUsage::storage | gfx::BufferUsage::indirect;
        bd.name = "ground node list";
        v.list = device.createBuffer(bd);
    }
    if (!v.readback[ring])
    {
        gfx::BufferDesc bd;
        bd.size = readBytes;
        bd.memory = gfx::Memory::readback;
        bd.name = "ground node list readback";
        v.readback[ring] = device.createBuffer(bd);
    }
    const gfx::TransientAllocation constants = device.transient(sizeof(GroundView), 16);
    const gfx::TransientAllocation header = device.transient(gpu::kGroundListItems, 16);
    if (!v.list || !constants || !header)
        return;  // logged by the graphics layer

    GroundView g{};
    float planes[6][4];
    scene::viewPlanes(view, planes);
    for (int k = 0; k < 6; ++k)
        g.planes[k] = {planes[k][0], planes[k][1], planes[k][2], planes[k][3]};
    g.camera = {view.position[0], view.position[1], view.position[2], 0.0f};
    levelRanges(view, g);
    g.counts = {capacity, capacity, s.levels, kGridSquares};
    std::memcpy(constants.data, &g, sizeof(g));

    // The header: both draws with no instances yet, the full nodes' items first and the quarters'
    // after `capacity` of them, each read by its instance index. The grids' index ranges are the
    // terrain draw's (M4.5); until it sets them the draws have no indices.
    uint8_t bytes[gpu::kGroundListItems] = {};
    gfx::DrawIndexedArgs args{};
    std::memcpy(bytes + gpu::kGroundListFullArgs, &args, sizeof(args));
    std::memcpy(bytes + gpu::kGroundListQuarterArgs, &args, sizeof(args));
    const uint32_t one = 1;
    std::memcpy(bytes + gpu::kGroundListDrawCount, &one, 4);
    std::memcpy(header.data, bytes, sizeof(bytes));

    SelectPush push{};
    push.viewBuffer = device.descriptor(constants.buffer);
    push.viewOffset = static_cast<uint32_t>(constants.offset);
    push.nodes = device.descriptor(s.table);
    push.list = device.descriptor(v.list);
    cmd.copy(header.buffer, header.offset, v.list, 0, gpu::kGroundListItems);
    cmd.dispatch(s.selectPipeline, &push, sizeof(push), (capacity + 63) / 64, 1, 1, "ground select");
    if (v.readback[ring] && cmd.copy(v.list, 0, v.readback[ring], 0, readBytes))
    {
        v.frame[ring] = s.frame;
        v.constants[ring] = g;
    }
}

} // namespace

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || s.selectPipeline)
        return;
    gfx::ComputePipelineDesc select;
    select.name = "ground select";
    select.module = "groundpasses";
    select.entry = "csSelect";
    s.selectPipeline = device->createComputePipeline(select);
    if (const char* check = std::getenv("BF2_REND_VK_GROUND_CHECK"))
        s.check = std::atoi(check) != 0;
    if (const char* debug = std::getenv("BF2_REND_VK_GROUND_DEBUG"))
        s.debug = std::atoi(debug) != 0;
    if (s.check)
        logf("check on (BF2_REND_VK_GROUND_CHECK): every frame's node list against the CPU's selection");
    if (s.debug)
    {
        gfx::PipelineDesc pd;
        pd.name = "ground debug";
        pd.module = "groundpasses";
        pd.vertexEntry = "debugVs";
        pd.fragmentEntry = "debugPs";
        pd.topology = gfx::Topology::lineList;
        pd.colourCount = 1;
        pd.colourFormats[0] = scene::kColourFormat;
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = false;
        pd.depthStencil.depthWrite = false;
        s.debugPipeline = device->createPipeline(pd);
        logf("debug view on (BF2_REND_VK_GROUND_DEBUG): the selected nodes' outlines, coloured by level");
    }
}

void update(gfx::CommandList& cmd, const scene::View& view)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || !s.selectPipeline)
        return;
    if (s.generation != heightfield::generation())
    {
        s.generation = heightfield::generation();
        build(*device);
    }
    ++s.frame;
    if (s.nodes.empty())
        return;
    select(*device, cmd, view, ViewSlot::main);
    if (device->timing())
    {
        const uint64_t squares = uint64_t(kGridSquares) * kGridSquares;
        device->addCount("ground nodes", s.nodes.size());
        device->addCount("ground visible nodes", s.last.visible);
        device->addCount("ground full nodes", s.last.full);
        device->addCount("ground quarters", s.last.quarters);
        device->addCount("ground dropped", s.last.dropped);
        device->addCount("ground triangles", s.last.full * squares * 2 + s.last.quarters * squares / 2);
    }
}

gfx::Buffer nodeTable()
{
    return state().table;
}

uint32_t nodeCount()
{
    return static_cast<uint32_t>(state().nodes.size());
}

uint32_t capacity()
{
    return nodeCount();
}

gfx::Buffer list(ViewSlot slot)
{
    return slot < ViewSlot::count ? state().views[static_cast<uint32_t>(slot)].list : gfx::Buffer();
}

void drawDebug(gfx::CommandList& cmd, const scene::FrameRef& frame)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const ViewState& v = s.views[static_cast<uint32_t>(ViewSlot::main)];
    if (!s.debug || !s.debugPipeline || !device || !v.list || !heightfield::table())
        return;
    cmd.setPipeline(s.debugPipeline);
    for (uint32_t quarter = 0; quarter < 2; ++quarter)
    {
        DebugPush push{};
        push.frameBuffer = frame.buffer;
        push.frameOffset = frame.offset;
        push.table = heightfield::table();
        push.nodes = device->descriptor(s.table);
        push.list = device->descriptor(v.list);
        push.capacity = static_cast<uint32_t>(s.nodes.size());
        push.quarter = quarter;
        push.lift = kDebugLift;
        cmd.pushConstants(&push, sizeof(push));
        cmd.draw(push.capacity * kDebugVertices);
    }
}

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.check && s.checkedFrames)
        logf("check: %llu frames, %llu items, %llu mismatched in %llu frames, %llu near a threshold",
             static_cast<unsigned long long>(s.checkedFrames), static_cast<unsigned long long>(s.checkedItems),
             static_cast<unsigned long long>(s.mismatchedItems), static_cast<unsigned long long>(s.mismatchedFrames),
             static_cast<unsigned long long>(s.excusedItems));
    destroyTree(device);
    s.selectPipeline = gfx::Pipeline();
    s.debugPipeline = gfx::Pipeline();
    s.generation = ~uint64_t(0);
}

} // namespace ground
} // namespace rendvk
