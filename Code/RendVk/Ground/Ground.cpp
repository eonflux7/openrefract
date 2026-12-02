// rend-rewrite M4.4, M4.5: the ground's quadtree, its selection per view and its draw (Ground.h).
#include "Ground.h"

#include "Blocks.h"
#include "../D3D9Off/Bridge.h"
#include "../Heightfield/Heightfield.h"
#include "../Material/Blocks.h"
#include "../Material/Material.h"
#include "../Overlay/Overlay.h"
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
    scene::LightReach lights;  // M6.7; none for a depth view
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
    uint32_t kind;  // the kind of item to draw (Blocks.h)
    float lift;
};

// Shaders/grounddraw.slang, DrawPush.
struct DrawPush
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t viewBuffer;
    uint32_t viewOffset;
    uint32_t nodes;
    uint32_t list;
    uint32_t table;
    uint32_t surfaces;
    uint32_t surfacesOffset;
    uint32_t normalSampler;
    float zoom;
    uint32_t capacity;
    uint32_t checkOut;
    uint32_t checkItems;
    uint32_t overlayBuffer;  // M5.7: the view's overlay block; 0 none
    uint32_t overlayOffset;
};
static_assert(sizeof(DrawPush) <= 128, "DrawPush fits the push constants");

// The grid's vertices per side, and in all.
// The ground's copy of the regions' terrain blocks (M6.11; grounddraw.slang, GroundSurfaces).
constexpr uint32_t kSurfaceRegions = 16;
constexpr uint32_t kSurfaceBytes = material::gpu::kTerrainBlockRows * material::gpu::kRowBytes;
static_assert(kSurfaceRegions * kSurfaceBytes <= gfx::kUniformRangeBytes, "the surfaces fit a uniform buffer");

constexpr uint32_t kGridSide = kGridSquares + 1;
constexpr uint32_t kGridVertices = kGridSide * kGridSide;

// The debug view: segments per side of a node's outline, and its lift above the ground.
constexpr uint32_t kDebugSegments = 8;
constexpr float kDebugLift = 0.5f;
constexpr uint32_t kDebugVertices = 4 * kDebugSegments * 2;

// The node lists' headers (and, when checking, their items) are copied into one of these readback
// buffers each frame and read when it comes round again: at least the device's frames in flight.
constexpr uint32_t kRing = 3;
// The check logs at most this many mismatched frames in detail.
constexpr uint32_t kCheckDetails = 8;
// The draw check reads back the vertices of at most this many items of each kind.
constexpr uint32_t kCheckItems = 128;
// The draw check's tolerances, metres: a drawn height against the ground's, and the two sides of an
// edge against each other.
constexpr float kHeightTolerance = 0.005f;
constexpr float kCrackTolerance = 0.01f;

using gpu::GroundNode;
using gpu::GroundView;

// The views a frame selects for: the main view, then up to scene::kMaxDepthViews depth views.
constexpr uint32_t kViews = 1 + scene::kMaxDepthViews;

struct ViewState
{
    gfx::Buffer list;
    gfx::Buffer readback[kRing];
    uint64_t frame[kRing] = {};      // the frame each readback holds; 0 for none
    GroundView constants[kRing] = {}; // the view it was selected for, for the check
    gfx::Buffer vertices[kRing];      // the draw check's vertices of that frame
    GroundView current = {};          // this frame's view, for the draw
    bool selected = false;            // the selection ran this frame
};

// The draw check's totals.
struct DrawCheck
{
    uint64_t frames = 0;
    uint64_t heights = 0;      // unmorphed vertices compared with the ground
    uint64_t badHeights = 0;
    float worstHeight = 0.0f;
    uint64_t triangles = 0;    // triangles of unmorphed squares at their region's spacing
    uint64_t badTriangles = 0;
    float worstTriangle = 0.0f;
    uint64_t edges = 0;        // edge vertices compared with the item across
    uint64_t cracks = 0;
    float worstEdge = 0.0f;
    uint64_t regionEdges = 0;  // of them, where two regions meet
    uint64_t snapped = 0;      // vertices the edge rule placed
    uint64_t truncated = 0;    // frames with more items than the check reads back
    uint32_t details = 0;
};

// A grid's index range: the full grid and the half grid, each in both splits, in kind order.
struct GridRange
{
    uint32_t first = 0;
    uint32_t count = 0;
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
    // The main view's, then the depth views' (M6.5).
    ViewState views[kViews];
    gfx::Pipeline selectPipeline;
    gfx::Pipeline debugPipeline;
    gfx::Pipeline drawPipeline;
    gfx::Pipeline depthPipeline;  // the depth views' (M6.5): vsGround alone
    gfx::Pipeline checkPipeline;
    gfx::Buffer grid;                    // the grids' 16-bit indices
    GridRange ranges[gpu::kGroundKinds];
    uint32_t normalSampler = 0;
    std::vector<material::Instance> surfaces;  // per region
    DrawCheck drawCheck;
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
    return gpu::kGroundListItems + gpu::kGroundLists * capacity * gpu::kGroundItemBytes;
}

uint32_t kindCount(const uint8_t* list, uint32_t kind, uint32_t capacity)
{
    uint32_t n = 0;
    std::memcpy(&n, list + gpu::kGroundListArgs + kind * gpu::kGroundArgsBytes + 4, 4);
    return std::min(n, capacity);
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
    if (covering >= 0 && rects[covering].region->desc.split == heightfield::Split::mainDiagonal)
        n.links.w |= gpu::kGroundNodeMainSplit;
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
            for (gfx::Buffer& b : v.vertices)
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

    // A region whose spacing is no level's cannot be found by the edge rule (Shaders/ground.slang,
    // levelOfSpacing): its edges with finer regions are not joined. Logged.
    for (const RegionRect& r : rects)
    {
        const float levels = std::log2(rootSize / float(kGridSquares) / r.spacing);
        if (std::fabs(levels - std::round(levels)) > 1e-3f)
            logf("region %s: its spacing %.4g m is no level's; its edges with finer regions are not joined",
                 r.region->desc.name, r.spacing);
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
    std::vector<uint64_t> gpuItems;
    uint32_t misfiled = 0;  // items in a list of the wrong kind
    for (uint32_t list = 0; list < gpu::kGroundLists; ++list)
    {
        const uint32_t kind = list % gpu::kGroundKinds;
        const uint8_t* at = bytes + gpu::kGroundListItems + list * capacity * gpu::kGroundItemBytes;
        for (uint32_t i = 0, n = kindCount(bytes, list, capacity); i < n; ++i)
        {
            uint32_t word[2];
            std::memcpy(word, at + i * gpu::kGroundItemBytes, 8);
            gpuItems.push_back(uint64_t(word[0]) << 32 | word[1]);
            const bool quarter = (word[1] & gpu::kGroundItemQuarter) != 0;
            const bool mainSplit = word[0] < s.nodes.size() && (s.nodes[word[0]].links.w & gpu::kGroundNodeMainSplit);
            if (kind != (quarter ? 2u : 0u) + (mainSplit ? 1u : 0u))
                ++misfiled;
        }
    }
    std::sort(gpuItems.begin(), gpuItems.end());

    std::vector<uint64_t> cpuItems;
    std::vector<uint8_t> loose;
    cpuSelect(g, cpuItems, loose);
    std::vector<uint64_t> differ;
    std::set_symmetric_difference(gpuItems.begin(), gpuItems.end(), cpuItems.begin(), cpuItems.end(),
                                  std::back_inserter(differ));
    uint32_t mismatched = misfiled, excused = 0;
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

// ---- The draw check (Shaders/grounddraw.slang, csCheckDraw) ----

// Heightfield.h's ground on the CPU, as Shaders/heightfield.slang evaluates it: the plane of the grid
// triangle under the point, of the covering region of highest priority (the first on a tie).
float regionHeightCpu(const heightfield::Region& r, float x, float z)
{
    const heightfield::RegionDesc& d = r.desc;
    const float gx = (x - d.originX) * (1.0f / d.spacingX), gz = (z - d.originZ) * (1.0f / d.spacingZ);
    const int sx = static_cast<int>(std::floor(gx)), sz = static_cast<int>(std::floor(gz));
    const float fx = gx - float(sx), fz = gz - float(sz);
    const auto h = [&](int c, int row) {
        c = std::min(std::max(c, 0), int(d.columns) - 1);
        row = std::min(std::max(row, 0), int(d.rows) - 1);
        return r.samples[size_t(row) * d.columns + c] / 65535.0f * d.heightScale + d.heightOffset;
    };
    const float h00 = h(sx, sz), h10 = h(sx + 1, sz), h01 = h(sx, sz + 1), h11 = h(sx + 1, sz + 1);
    if (d.split == heightfield::Split::mainDiagonal)
        return fx >= fz ? h00 + (h10 - h00) * fx + (h11 - h10) * fz : h00 + (h11 - h01) * fx + (h01 - h00) * fz;
    return fx + fz < 1.0f ? h00 + (h10 - h00) * fx + (h01 - h00) * fz
                          : h11 + (h01 - h11) * (1.0f - fx) + (h10 - h11) * (1.0f - fz);
}

float groundHeightCpu(float x, float z, int32_t& region)
{
    region = -1;
    float height = 0.0f;
    for (uint32_t i = 0; i < heightfield::regionCount(); ++i)
    {
        const heightfield::Region& r = *heightfield::region(i);
        const heightfield::RegionDesc& d = r.desc;
        const float gx = (x - d.originX) * (1.0f / d.spacingX), gz = (z - d.originZ) * (1.0f / d.spacingZ);
        const bool covers = gx >= 0.0f && gz >= 0.0f && gx <= float(d.columns - 1) && gz <= float(d.rows - 1);
        if (covers && (region < 0 || d.priority > heightfield::region(uint32_t(region))->desc.priority))
        {
            region = static_cast<int32_t>(i);
            height = regionHeightCpu(r, x, z);
        }
    }
    return height;
}

// One item the check read back: its square, its grid and its vertices (x, y, z, w per vertex
// column + row * kGridSide; w the morph, or -1 less it where the edge rule placed the vertex).
struct CheckItem
{
    uint32_t node;
    uint32_t region;
    uint32_t kind;
    float x0, z0, side, spacing;
    uint32_t squares;
    const float* v;
    const float* at(uint32_t c, uint32_t r) const { return v + (size_t(r) * kGridSide + c) * 4; }
};

// The ground item `b` draws along its side facing direction (-dx, -dz) at along-coordinate `t`: the
// line between its two edge vertices around `t`. False if that side is not on the line `line` (the
// other coordinate of the edge looked across) or `t` is not on it: a point just across a corner can
// lie on the boundary of an item whose facing side is elsewhere.
bool sideHeight(const CheckItem& b, int dx, int dz, float line, float t, float& y)
{
    // b's side facing the item it was found from lies opposite the outward direction.
    const bool alongZ = dx != 0;
    const uint32_t fixed = (alongZ ? dx > 0 : dz > 0) ? 0u : b.squares;
    const float sideLine = (alongZ ? b.x0 : b.z0) + (fixed ? b.side : 0.0f);
    if (std::fabs(sideLine - line) > b.side * 1e-5f)
        return false;
    const float* prev = nullptr;
    for (uint32_t i = 0; i <= b.squares; ++i)
    {
        const float* p = alongZ ? b.at(fixed, i) : b.at(i, fixed);
        const float along = alongZ ? p[2] : p[0];
        if (prev)
        {
            const float a = alongZ ? prev[2] : prev[0];
            if (t >= a - 1e-4f && t <= along + 1e-4f)
            {
                const float f = along > a ? std::min(std::max((t - a) / (along - a), 0.0f), 1.0f) : 0.0f;
                y = prev[1] + (p[1] - prev[1]) * f;
                return true;
            }
        }
        prev = p;
    }
    return false;
}

// Compares the drawn vertices of one frame with the ground (unmorphed vertices, and the triangles of
// unmorphed squares at their region's spacing, which show the split) and each item's edges with the
// items across them (cracks).
void checkDraw(const GroundView& g, const uint8_t* list, const float* vertices, uint64_t frame)
{
    State& s = state();
    DrawCheck& c = s.drawCheck;
    const uint32_t capacity = static_cast<uint32_t>(s.nodes.size());
    std::vector<CheckItem> items;
    bool truncated = false;
    for (uint32_t l = 0; l < gpu::kGroundLists; ++l)
    {
        const uint32_t kind = l % gpu::kGroundKinds;
        const uint32_t n = kindCount(list, l, capacity);
        truncated |= n > kCheckItems;
        for (uint32_t i = 0; i < std::min(n, kCheckItems); ++i)
        {
            uint32_t word[2];
            std::memcpy(word, list + gpu::kGroundListItems + (l * capacity + i) * gpu::kGroundItemBytes, 8);
            if (word[0] >= s.nodes.size())
                continue;
            const GroundNode& node = s.nodes[word[0]];
            CheckItem it;
            it.node = word[0];
            it.region = node.links.z;
            it.kind = kind;
            it.x0 = node.rect.x;
            it.z0 = node.rect.y;
            it.side = node.rect.z;
            it.spacing = g.levels[word[1] & 0xFF].w;
            it.squares = kind >= 2 ? kGridSquares / 2 : kGridSquares;
            it.v = vertices + (size_t(l) * kCheckItems + i) * kGridVertices * 4;
            items.push_back(it);
        }
    }
    c.truncated += truncated;
    ++c.frames;


    uint64_t badHeights = 0, badTriangles = 0, cracks = 0;
    float worstHeight = 0.0f, worstTriangle = 0.0f, worstEdge = 0.0f;
    for (const CheckItem& a : items)
    {
        // Heights and splits.
        const heightfield::Region* region = heightfield::region(a.region);
        const float regionSpacing = region ? std::max(region->desc.spacingX, region->desc.spacingZ) : 0.0f;
        const bool atSpacing = std::fabs(a.spacing - regionSpacing) <= regionSpacing * 1e-3f;
        const bool mainSplit = (a.kind & 1) != 0;
        for (uint32_t r = 0; r <= a.squares; ++r)
            for (uint32_t col = 0; col <= a.squares; ++col)
            {
                const float* p = a.at(col, r);
                if (p[3] < 0.0f)
                    ++c.snapped;
                if (p[3] != 0.0f)
                    continue;
                int32_t at;
                const float d = std::fabs(p[1] - groundHeightCpu(p[0], p[2], at));
                ++c.heights;
                worstHeight = std::max(worstHeight, d);
                badHeights += d > kHeightTolerance;
                if (!atSpacing || r == a.squares || col == a.squares)
                    continue;
                const float* q[4] = {p, a.at(col + 1, r), a.at(col, r + 1), a.at(col + 1, r + 1)};
                if (q[1][3] != 0.0f || q[2][3] != 0.0f || q[3][3] != 0.0f)
                    continue;
                // The square's two triangles as the index buffer splits it (corners 0 to 3: (c, r),
                // (c + 1, r), (c, r + 1), (c + 1, r + 1)).
                static const int kAnti[2][3] = {{0, 1, 2}, {1, 3, 2}};
                static const int kMain[2][3] = {{0, 1, 3}, {0, 3, 2}};
                for (int t = 0; t < 2; ++t)
                {
                    const int* k = mainSplit ? kMain[t] : kAnti[t];
                    const float cx = (q[k[0]][0] + q[k[1]][0] + q[k[2]][0]) / 3.0f;
                    const float cz = (q[k[0]][2] + q[k[1]][2] + q[k[2]][2]) / 3.0f;
                    const float cy = (q[k[0]][1] + q[k[1]][1] + q[k[2]][1]) / 3.0f;
                    const float e = std::fabs(cy - groundHeightCpu(cx, cz, at));
                    ++c.triangles;
                    worstTriangle = std::max(worstTriangle, e);
                    badTriangles += e > kHeightTolerance;
                }
            }

        // Edges: each edge vertex against the item across, where one is drawn.
        for (int sideIndex = 0; sideIndex < 4; ++sideIndex)
        {
            const int dx = sideIndex == 0 ? -1 : sideIndex == 1 ? 1 : 0;
            const int dz = sideIndex == 2 ? -1 : sideIndex == 3 ? 1 : 0;
            const bool alongZ = dx != 0;
            const uint32_t fixed = (alongZ ? dx > 0 : dz > 0) ? a.squares : 0u;
            for (uint32_t i = 0; i <= a.squares; ++i)
            {
                const float* p = alongZ ? a.at(fixed, i) : a.at(i, fixed);
                const float qx = p[0] + float(dx) * a.spacing * 0.25f, qz = p[2] + float(dz) * a.spacing * 0.25f;
                for (const CheckItem& b : items)
                {
                    if (&b == &a || qx < b.x0 || qx > b.x0 + b.side || qz < b.z0 || qz > b.z0 + b.side)
                        continue;
                    float y;
                    if (!sideHeight(b, dx, dz, alongZ ? p[0] : p[2], alongZ ? p[2] : p[0], y))
                        continue;
                    const float d = std::fabs(p[1] - y);
                    ++c.edges;
                    c.regionEdges += a.region != b.region;
                    worstEdge = std::max(worstEdge, d);
                    if (d > kCrackTolerance)
                    {
                        ++cracks;
                        if (c.details < kCheckDetails)
                        {
                            ++c.details;
                            logf("check: frame %llu: crack of %.3f m at (%.1f, %.1f): node %u (region %u, %.4g m) "
                                 "against node %u (region %u, %.4g m)",
                                 static_cast<unsigned long long>(frame), d, p[0], p[2], a.node, a.region, a.spacing,
                                 b.node, b.region, b.spacing);
                        }
                    }
                    break;
                }
            }
        }
    }
    c.badHeights += badHeights;
    c.badTriangles += badTriangles;
    c.cracks += cracks;
    c.worstHeight = std::max(c.worstHeight, worstHeight);
    c.worstTriangle = std::max(c.worstTriangle, worstTriangle);
    c.worstEdge = std::max(c.worstEdge, worstEdge);
    if ((badHeights || badTriangles) && c.details < kCheckDetails)
    {
        ++c.details;
        logf("check: frame %llu: %llu heights off by up to %.4f m, %llu triangles by up to %.4f m",
             static_cast<unsigned long long>(frame), static_cast<unsigned long long>(badHeights), worstHeight,
             static_cast<unsigned long long>(badTriangles), worstTriangle);
    }
}

void logDrawCheck()
{
    const DrawCheck& c = state().drawCheck;
    logf("check: draw: %llu frames; %llu unmorphed vertices, %llu off the ground (worst %.4f m); %llu triangles at "
         "their region's spacing, %llu off (worst %.4f m); %llu edge vertices against the item across (%llu where "
         "regions meet), %llu cracks (worst %.4f m); %llu vertices placed by the edge rule; %llu frames truncated",
         static_cast<unsigned long long>(c.frames), static_cast<unsigned long long>(c.heights),
         static_cast<unsigned long long>(c.badHeights), c.worstHeight, static_cast<unsigned long long>(c.triangles),
         static_cast<unsigned long long>(c.badTriangles), c.worstTriangle, static_cast<unsigned long long>(c.edges),
         static_cast<unsigned long long>(c.regionEdges), static_cast<unsigned long long>(c.cracks), c.worstEdge,
         static_cast<unsigned long long>(c.snapped), static_cast<unsigned long long>(c.truncated));
}

// Selects the nodes of view `index` (0 the main view, 1 + i depth view i): inside `view`'s frustum,
// split by their distance from `camera` with the ranges of `camera`'s projection, so a depth view
// draws the ground as the main view does where both see it (M6.5).
void select(gfx::Device& device, gfx::CommandList& cmd, const scene::View& view, const scene::View& camera,
            uint32_t index)
{
    State& s = state();
    ViewState& v = s.views[index];
    const uint32_t capacity = static_cast<uint32_t>(s.nodes.size());
    const uint32_t readBytes = s.check ? listBytes(capacity) : gpu::kGroundListItems;

    // The list of the frame that last used this readback buffer, which the GPU has finished.
    const uint32_t ring = static_cast<uint32_t>(s.frame % kRing);
    if (v.frame[ring])
    {
        if (const uint8_t* bytes = static_cast<const uint8_t*>(device.mapped(v.readback[ring])))
        {
            if (index == 0)
            {
                s.last.full = s.last.quarters = 0;
                for (uint32_t l = 0; l < gpu::kGroundLists; ++l)
                    (l % gpu::kGroundKinds >= 2 ? s.last.quarters : s.last.full) += kindCount(bytes, l, ~0u);
                std::memcpy(&s.last.dropped, bytes + gpu::kGroundListDropped, 4);
                std::memcpy(&s.last.visible, bytes + gpu::kGroundListVisible, 4);
                if (!s.firstLogged)
                {
                    s.firstLogged = true;
                    logf("first selection: %u full nodes, %u quarters, %u nodes in view, %u dropped; view zoom %.3g",
                         s.last.full, s.last.quarters, s.last.visible, s.last.dropped, view.zoom);
                }
            }
            if (s.check)
            {
                checkList(v.constants[ring], bytes, v.frame[ring]);
                if (const float* drawn = v.vertices[ring] ? static_cast<const float*>(device.mapped(v.vertices[ring])) : nullptr)
                    checkDraw(v.constants[ring], bytes, drawn, v.frame[ring]);
                if (s.drawCheck.frames % 600 == 0)
                    logDrawCheck();
            }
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
    if (s.check && !v.vertices[ring] && s.checkPipeline)
    {
        gfx::BufferDesc bd;
        bd.size = uint64_t(gpu::kGroundLists) * kCheckItems * kGridVertices * 16;
        bd.usage = gfx::BufferUsage::storage;
        bd.memory = gfx::Memory::readback;
        bd.name = "ground draw check vertices";
        v.vertices[ring] = device.createBuffer(bd);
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
    g.camera = {camera.position[0], camera.position[1], camera.position[2], 0.0f};
    levelRanges(camera, g);
    g.counts = {capacity, capacity, s.levels, kGridSquares};
    std::memcpy(constants.data, &g, sizeof(g));

    // The header: each list's draw with its kind's grid index range and no instances yet, its items
    // from instance list * capacity.
    uint8_t bytes[gpu::kGroundListItems] = {};
    for (uint32_t list = 0; list < gpu::kGroundLists; ++list)
    {
        const uint32_t kind = list % gpu::kGroundKinds;
        gfx::DrawIndexedArgs args{};
        args.indexCount = s.ranges[kind].count;
        args.firstIndex = s.ranges[kind].first;
        args.firstInstance = list * capacity;
        std::memcpy(bytes + gpu::kGroundListArgs + list * gpu::kGroundArgsBytes, &args, sizeof(args));
    }
    const uint32_t draws = gpu::kGroundLists;
    std::memcpy(bytes + gpu::kGroundListDrawCount, &draws, 4);
    std::memcpy(header.data, bytes, sizeof(bytes));

    SelectPush push{};
    push.viewBuffer = device.descriptor(constants.buffer);
    push.viewOffset = static_cast<uint32_t>(constants.offset);
    push.nodes = device.descriptor(s.table);
    push.list = device.descriptor(v.list);
    if (index == 0)
        push.lights = scene::lightReach();
    cmd.copy(header.buffer, header.offset, v.list, 0, gpu::kGroundListItems);
    cmd.dispatch(s.selectPipeline, &push, sizeof(push), (capacity + 63) / 64, 1, 1,
                 index == 0 ? "ground select" : "ground select depth view");
    v.current = g;
    v.selected = true;
    if (s.check && v.vertices[ring] && s.checkPipeline)
    {
        DrawPush dp{};
        dp.viewBuffer = push.viewBuffer;
        dp.viewOffset = push.viewOffset;
        dp.nodes = push.nodes;
        dp.list = push.list;
        dp.table = heightfield::table();
        dp.capacity = capacity;
        dp.checkOut = device.descriptor(v.vertices[ring]);
        dp.checkItems = kCheckItems;
        cmd.dispatch(s.checkPipeline, &dp, sizeof(dp), (kCheckItems * kGridVertices + 63) / 64, gpu::kGroundLists, 1,
                     "ground draw check");
    }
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

    // The grids: per kind, the squares of the full grid or of the half grid (its first kGridSquares
    // / 2 columns and rows), each split into two counter-clockwise triangles (seen from above,
    // x right and z up) along the kind's diagonal.
    std::vector<uint16_t> indices;
    for (uint32_t kind = 0; kind < gpu::kGroundKinds; ++kind)
    {
        const uint32_t squares = kind >= 2 ? kGridSquares / 2 : kGridSquares;
        const bool mainSplit = (kind & 1) != 0;
        s.ranges[kind].first = static_cast<uint32_t>(indices.size());
        for (uint32_t r = 0; r < squares; ++r)
            for (uint32_t c = 0; c < squares; ++c)
            {
                const uint16_t v00 = static_cast<uint16_t>(r * kGridSide + c), v10 = static_cast<uint16_t>(v00 + 1);
                const uint16_t v01 = static_cast<uint16_t>(v00 + kGridSide), v11 = static_cast<uint16_t>(v01 + 1);
                const uint16_t anti[6] = {v00, v10, v01, v10, v11, v01};
                const uint16_t main[6] = {v00, v10, v11, v00, v11, v01};
                indices.insert(indices.end(), mainSplit ? main : anti, (mainSplit ? main : anti) + 6);
            }
        s.ranges[kind].count = static_cast<uint32_t>(indices.size()) - s.ranges[kind].first;
    }
    gfx::BufferDesc gd;
    gd.size = indices.size() * sizeof(uint16_t);
    gd.usage = gfx::BufferUsage::index;
    gd.name = "ground grids";
    s.grid = device->createBuffer(gd);
    if (s.grid && !device->upload(s.grid, 0, indices.data(), gd.size))
    {
        device->destroy(s.grid);
        s.grid = gfx::Buffer();
    }

    gfx::PipelineDesc draw;
    draw.name = "ground";
    draw.module = "grounddraw";
    draw.vertexEntry = "vsGround";
    draw.fragmentEntry = "psGround";
    draw.topology = gfx::Topology::triangleList;
    draw.cull = gfx::CullMode::back;
    draw.frontFace = gfx::FrontFace::counterClockwise;
    scene::describeTargets(draw, scene::kWritesMotion);
    draw.depthFormat = scene::kDepthFormat;
    draw.depthStencil.depthTest = true;
    draw.depthStencil.depthWrite = true;
    draw.depthStencil.depthCompare = scene::kDepthCompare;
    s.drawPipeline = device->createPipeline(draw);
    // The depth views' (M6.5): the same vertices into a depth target alone.
    gfx::PipelineDesc depth;
    depth.name = "ground depth view";
    depth.module = "grounddraw";
    depth.vertexEntry = "vsGround";
    depth.fragmentEntry = nullptr;
    depth.topology = gfx::Topology::triangleList;
    depth.cull = gfx::CullMode::back;
    depth.frontFace = gfx::FrontFace::counterClockwise;
    depth.depthFormat = scene::kDepthViewFormat;
    depth.depthStencil.depthTest = true;
    depth.depthStencil.depthWrite = true;
    depth.depthStencil.depthCompare = scene::kDepthCompare;
    depth.depthBiasSlope = scene::depthViewBiasSlope();
    depth.depthBiasClamp = scene::kDepthViewBiasClamp;
    s.depthPipeline = device->createPipeline(depth);
    gfx::SamplerDesc normals;
    normals.addressU = normals.addressV = normals.addressW = gfx::AddressMode::clamp;
    s.normalSampler = device->sampler(normals);
    if (const char* check = std::getenv("BF2_REND_VK_GROUND_CHECK"))
        s.check = std::atoi(check) != 0;
    if (const char* debug = std::getenv("BF2_REND_VK_GROUND_DEBUG"))
        s.debug = std::atoi(debug) != 0;
    if (s.check)
    {
        gfx::ComputePipelineDesc check;
        check.name = "ground draw check";
        check.module = "grounddraw";
        check.entry = "csCheckDraw";
        s.checkPipeline = device->createComputePipeline(check);
        logf("check on (BF2_REND_VK_GROUND_CHECK): every frame's node list against the CPU's selection, and the "
             "vertices of up to %u items of each kind against the ground and across their edges",
             kCheckItems);
    }
    if (s.debug)
    {
        gfx::PipelineDesc pd;
        pd.name = "ground debug";
        pd.module = "groundpasses";
        pd.vertexEntry = "debugVs";
        pd.fragmentEntry = "debugPs";
        pd.topology = gfx::Topology::lineList;
        scene::describeTargets(pd, 0);
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = false;
        pd.depthStencil.depthWrite = false;
        s.debugPipeline = device->createPipeline(pd);
        logf("debug view on (BF2_REND_VK_GROUND_DEBUG): the selected nodes' outlines, coloured by level");
    }
}

void releaseTree()
{
    State& s = state();
    if (s.nodes.empty())
        return;
    destroyTree(bridge::device());
    logf("tree released");
}

void update(gfx::CommandList& cmd, const scene::View& view, const scene::View* depthViews, uint32_t depthCount)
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
    for (ViewState& v : s.views)
        v.selected = false;
    if (s.nodes.empty())
        return;
    select(*device, cmd, view, view, 0);
    for (uint32_t i = 0; i < depthCount && 1 + i < kViews; ++i)
        select(*device, cmd, depthViews[i], view, 1 + i);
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

void drawDepth(gfx::CommandList& cmd, uint32_t view, const scene::FrameRef& frame)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (1 + view >= kViews || !device || !s.depthPipeline || !s.grid || !heightfield::table())
        return;
    const ViewState& v = s.views[1 + view];
    if (!v.selected || !v.list)
        return;
    const gfx::TransientAllocation constants = device->transient(sizeof(GroundView), 16);
    if (!constants)
        return;  // logged by the graphics layer
    std::memcpy(constants.data, &v.current, sizeof(GroundView));
    DrawPush push{};
    push.frameBuffer = frame.buffer;
    push.frameOffset = frame.offset;
    push.viewBuffer = device->descriptor(constants.buffer);
    push.viewOffset = static_cast<uint32_t>(constants.offset);
    push.nodes = device->descriptor(s.table);
    push.list = device->descriptor(v.list);
    push.table = heightfield::table();
    push.zoom = 1.0f;
    push.capacity = static_cast<uint32_t>(s.nodes.size());
    cmd.setPipeline(s.depthPipeline);
    cmd.setIndexBuffer(s.grid, 0, gfx::IndexType::uint16);
    cmd.pushConstants(&push, sizeof(push));
    cmd.drawIndexedIndirect(v.list, gpu::kGroundListArgs, v.list, gpu::kGroundListDrawCount, gpu::kGroundLists);
}

void setSurface(uint32_t region, material::Instance surface)
{
    State& s = state();
    if (region >= s.surfaces.size())
        s.surfaces.resize(region + 1);
    s.surfaces[region] = surface;
}

void draw(gfx::CommandList& cmd, const scene::FrameRef& frame, float zoom)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const ViewState& v = s.views[static_cast<uint32_t>(ViewSlot::main)];
    if (!device || !s.drawPipeline || !s.grid || !v.selected || !v.list || !heightfield::table())
        return;
    const uint32_t regions = heightfield::regionCount();

    // The surfaces (M6.11): each region's terrain block copied into one uniform buffer for the frame
    // (grounddraw.slang, GroundSurfaces), read from the constant banks rather than held in
    // registers. A region without a surface is drawn with the first region's that has one, and
    // logged once.
    if (regions > kSurfaceRegions)
    {
        static bool logged = false;
        if (!logged)
            logf("%u regions; the ground draws the first %u (logged once)", regions, kSurfaceRegions);
        logged = true;
    }
    std::vector<const void*> table(std::min(regions, kSurfaceRegions), nullptr);
    const void* fallback = nullptr;
    for (uint32_t r = 0; r < table.size(); ++r)
    {
        table[r] = r < s.surfaces.size() ? material::block(s.surfaces[r]) : nullptr;
        if (!fallback)
            fallback = table[r];
    }
    if (!fallback)
    {
        static bool logged = false;
        if (!logged)
            logf("no region has a surface; the ground is not drawn (logged once)");
        logged = true;
        return;
    }
    for (uint32_t r = 0; r < table.size(); ++r)
        if (!table[r])
        {
            static bool logged = false;
            if (!logged)
                logf("region %u has no surface; drawn with another region's (logged once)", r);
            logged = true;
            table[r] = fallback;
        }

    const gfx::TransientAllocation surfaces = device->transient(table.size() * kSurfaceBytes, 256);
    const gfx::TransientAllocation constants = device->transient(sizeof(GroundView), 16);
    if (!surfaces.uniform || !constants)
        return;  // logged by the graphics layer
    for (size_t r = 0; r < table.size(); ++r)
        std::memcpy(static_cast<uint8_t*>(surfaces.data) + r * kSurfaceBytes, table[r], kSurfaceBytes);
    std::memcpy(constants.data, &v.current, sizeof(GroundView));

    DrawPush push{};
    push.frameBuffer = frame.buffer;
    push.frameOffset = frame.offset;
    push.viewBuffer = device->descriptor(constants.buffer);
    push.viewOffset = static_cast<uint32_t>(constants.offset);
    push.nodes = device->descriptor(s.table);
    push.list = device->descriptor(v.list);
    push.table = heightfield::table();
    push.surfaces = surfaces.uniform;
    push.surfacesOffset = 0;
    push.normalSampler = s.normalSampler;
    push.zoom = zoom > 0.0f ? zoom : 1.0f;
    push.capacity = static_cast<uint32_t>(s.nodes.size());
    // The ground overlay (M5.7), when the view has one this frame.
    if (!overlay::viewBlock(overlay::ViewSlot::main, push.overlayBuffer, push.overlayOffset))
        push.overlayBuffer = push.overlayOffset = 0;
    // Timed on its own inside the scene pass, whose time includes it.
    cmd.beginTiming("ground draw");
    cmd.setPipeline(s.drawPipeline);
    cmd.setIndexBuffer(s.grid, 0, gfx::IndexType::uint16);
    cmd.pushConstants(&push, sizeof(push));
    // Both halves of the lists (the nodes a listed light reaches and those none reaches) in one call,
    // through the lit pipeline: an unlit pipeline without the light walk took more registers than
    // the lit one once the frame constants and surfaces came from uniform buffers, and drew slower
    // (M6.11).
    cmd.drawIndexedIndirect(v.list, gpu::kGroundListArgs, v.list, gpu::kGroundListDrawCount, gpu::kGroundLists);
    cmd.endTiming();
}

void drawDebug(gfx::CommandList& cmd, const scene::FrameRef& frame)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const ViewState& v = s.views[static_cast<uint32_t>(ViewSlot::main)];
    if (!s.debug || !s.debugPipeline || !device || !v.list || !heightfield::table())
        return;
    cmd.setPipeline(s.debugPipeline);
    for (uint32_t kind = 0; kind < gpu::kGroundLists; ++kind)
    {
        DebugPush push{};
        push.frameBuffer = frame.buffer;
        push.frameOffset = frame.offset;
        push.table = heightfield::table();
        push.nodes = device->descriptor(s.table);
        push.list = device->descriptor(v.list);
        push.capacity = static_cast<uint32_t>(s.nodes.size());
        push.kind = kind;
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
    if (s.check && s.drawCheck.frames)
        logDrawCheck();
    destroyTree(device);
    if (device)
        device->destroy(s.grid);
    s.grid = gfx::Buffer();
    s.selectPipeline = gfx::Pipeline();
    s.debugPipeline = gfx::Pipeline();
    s.drawPipeline = gfx::Pipeline();
    s.depthPipeline = gfx::Pipeline();
    s.checkPipeline = gfx::Pipeline();
    s.normalSampler = 0;
    s.generation = ~uint64_t(0);
}

} // namespace ground
} // namespace rendvk
