// rend-rewrite M4.2: the retail import of the terrain's heights; see TerrainHeights.h. Built into the
// renderer image, which reaches the cluster through the host's class manager.
#include "../../RendDX9Abi/PluginAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"
#include "../../BF2/Physics/HeightmapCluster.h"

#include "TerrainHeights.h"

#include "../Heightfield/Heightfield.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace rendvk {
namespace retail {

namespace {

namespace world = ::dice::hfe::world;
using ::dice::hfe::Vec3;

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("[rend-vk] terrain heights: ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
    va_end(args);
}

world::IHeightmapCluster* cluster()
{
    ::dice::hfe::IBase* const found =
        ::dice::hfe::classManager->getSingleton(::renddx9abi::HostString("HeightmapCluster"));
    return static_cast<world::IHeightmapCluster*>(static_cast<void*>(found));
}

// One tile of the cluster as the import reads it.
struct Tile
{
    world::IHeightmap* map = nullptr;
    int columns = 0, rows = 0;  // samples
    int bits = 0;               // 8 or 16
    Vec3 scale{};               // metres per sample along x and z, metres per unit of height
    int posX = 0, posZ = 0;     // the world position of its centre sample
};

bool readTile(world::IHeightmap* map, Tile& t)
{
    if (!map)
        return false;
    t.map = map;
    map->getSize(t.columns, t.rows);
    t.bits = map->getBitResolution();
    t.scale = map->getScale();
    map->getPos(t.posX, t.posZ);
    return t.columns >= 2 && t.rows >= 2 && (t.bits == 8 || t.bits == 16) && t.scale.x > 0.0f && t.scale.z > 0.0f;
}

// Sample (c, r), counted from the tile's corner of lowest x and z.
int sample(const Tile& t, int c, int r)
{
    return t.map->getHeightFromGrid(c - t.columns / 2, r - t.rows / 2);
}

// The metres of one stored unit when a tile's samples are widened to 16 bits (an 8-bit sample s is
// stored as s * 256).
float unitOf(const Tile& t)
{
    return t.bits == 8 ? t.scale.y / 256.0f : t.scale.y;
}

// What the import made, for the check.
struct State
{
    bool loaded = false;
    world::IHeightmap* primary = nullptr;
    float tileSize = 0.0f;   // world units per sector
    int clusterSize = 0;
    float ringSpacing = 0.0f;  // 0 without a ring
    float primarySpacing = 0.0f;
    float primaryHalf = 0.0f;  // the primary's half extent
};

State& state()
{
    static State s;
    return s;
}

// The check (BF2_REND_VK_HEIGHTFIELD_CHECK): the points, how each is classed, and the comparison.
enum PointClass
{
    kPrimary,       // a primary sample or a point inside the primary away from its edge
    kRing,          // a ring sample or a point in the ring away from the tiles' seams
    kSeam,          // within a sample spacing of a boundary between tiles, where tiles disagree
    kClasses,
};
const char* const kClassNames[kClasses] = {"primary", "ring", "seams"};

void runCheck()
{
    const State& s = state();
    world::IHeightmapCluster* const c = cluster();
    if (!c || c->getPrimaryHeightmap() != s.primary)
        return;
    std::vector<float> points;
    std::vector<uint8_t> classes;
    const float T = s.tileSize;
    const float worldHalf = 0.5f * T * s.clusterSize;
    // Within this of a sector boundary a point is a seam point: the ring's first cell outside the
    // primary, and the cell either side of a boundary between ring tiles.
    auto nearBoundary = [&](float v) {
        if (s.ringSpacing <= 0.0f)
            return false;
        const float k = (v + worldHalf) / T;  // in sectors from the cluster's edge
        const float d = std::fabs(k - std::round(k)) * T;
        return d < s.ringSpacing * 1.01f && std::fabs(v) < worldHalf - s.ringSpacing * 1.01f;
    };
    auto classify = [&](float x, float z) -> uint8_t {
        const bool inPrimary = std::fabs(x) < s.primaryHalf - s.primarySpacing * 0.5f &&
                               std::fabs(z) < s.primaryHalf - s.primarySpacing * 0.5f;
        if (inPrimary)
            return kPrimary;
        if (nearBoundary(x) || nearBoundary(z))
            return kSeam;
        return kRing;
    };
    auto add = [&](float x, float z) {
        // The cluster's queries treat its outer edge as outside: leave it out.
        if (std::fabs(x) >= worldHalf - 0.01f || std::fabs(z) >= worldHalf - 0.01f)
            return;
        points.push_back(x);
        points.push_back(z);
        classes.push_back(classify(x, z));
    };
    // Every primary sample, every ring sample outside the primary, and random points.
    const int primarySamples = static_cast<int>(std::lround(2.0f * s.primaryHalf / s.primarySpacing)) + 1;
    for (int r = 0; r < primarySamples; ++r)
        for (int q = 0; q < primarySamples; ++q)
            add(-s.primaryHalf + q * s.primarySpacing, -s.primaryHalf + r * s.primarySpacing);
    if (s.ringSpacing > 0.0f)
    {
        const int ringSamples = static_cast<int>(std::lround(2.0f * worldHalf / s.ringSpacing)) + 1;
        for (int r = 0; r < ringSamples; ++r)
            for (int q = 0; q < ringSamples; ++q)
            {
                const float x = -worldHalf + q * s.ringSpacing, z = -worldHalf + r * s.ringSpacing;
                if (std::fabs(x) > s.primaryHalf || std::fabs(z) > s.primaryHalf)
                    add(x, z);
            }
    }
    uint32_t seed = 12345;
    auto random = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) / 16777216.0f;
    };
    for (int i = 0; i < 200000; ++i)
        add((random() * 2.0f - 1.0f) * worldHalf, (random() * 2.0f - 1.0f) * worldHalf);

    const size_t count = classes.size();
    heightfield::query(points, [points, classes, count](const heightfield::QueryResult& result) {
        const State& st = state();
        world::IHeightmapCluster* const cl = cluster();
        if (!cl || cl->getPrimaryHeightmap() != st.primary || result.heights.size() != count)
        {
            logf("check: the cluster changed before the query ran; not compared");
            return;
        }
        double worst[kClasses] = {}, sum[kClasses] = {};
        size_t n[kClasses] = {}, outside = 0;
        float worstAt[kClasses][2] = {};
        for (size_t i = 0; i < count; ++i)
        {
            const float x = points[i * 2], z = points[i * 2 + 1];
            if (result.regions[i] < 0)
            {
                ++outside;
                continue;
            }
            const double d = std::fabs(static_cast<double>(result.heights[i]) - cl->getHeightInWorldCoords(x, z));
            const int k = classes[i];
            ++n[k];
            sum[k] += d;
            if (d > worst[k])
            {
                worst[k] = d;
                worstAt[k][0] = x;
                worstAt[k][1] = z;
            }
        }
        for (int k = 0; k < kClasses; ++k)
            logf("check: %s: %zu points, largest difference %.4f m at (%.1f, %.1f), mean %.5f m", kClassNames[k], n[k],
                 worst[k], worstAt[k][0], worstAt[k][1], n[k] ? sum[k] / n[k] : 0.0);
        if (outside)
            logf("check: %zu points outside every region", outside);
    });
    logf("check: %zu points queued", count);
}

} // namespace

void terrainHeightsLoaded()
{
    State& s = state();
    s = State();
    world::IHeightmapCluster* const c = cluster();
    Tile primary;
    if (!c || !readTile(c->getPrimaryHeightmap(), primary))
    {
        logf("no heightmap cluster with a primary heightmap of 8 or 16 bits; the heightfield stays empty");
        heightfield::release();
        return;
    }
    const int N = c->getClusterSize();
    const int half = N / 2;
    const float T = static_cast<float>(c->getHeightmapSize());

    // The primary region at its full resolution.
    std::vector<uint16_t> primarySamples(size_t(primary.columns) * primary.rows);
    for (int r = 0; r < primary.rows; ++r)
        for (int q = 0; q < primary.columns; ++q)
        {
            const int v = sample(primary, q, r);
            primarySamples[size_t(r) * primary.columns + q] = static_cast<uint16_t>(primary.bits == 8 ? v << 8 : v);
        }
    std::vector<heightfield::RegionDesc> regions(1);
    heightfield::RegionDesc& p = regions[0];
    p.originX = primary.posX - 0.5f * (primary.columns - 1) * primary.scale.x;
    p.originZ = primary.posZ - 0.5f * (primary.rows - 1) * primary.scale.z;
    p.spacingX = primary.scale.x;
    p.spacingZ = primary.scale.z;
    p.columns = static_cast<uint32_t>(primary.columns);
    p.rows = static_cast<uint32_t>(primary.rows);
    p.heightScale = unitOf(primary) * 65535.0f;
    p.priority = 1;
    p.split = heightfield::Split::antiDiagonal;
    p.heights = primarySamples.data();
    p.name = "primary";

    // The ring, merged into one coarse region over the cluster. Every ring tile must have the same
    // size and scale, span a sector exactly and be centred in it; otherwise the ring is left out.
    Tile ring;
    std::vector<Tile> tiles(size_t(N) * N);
    bool ringOk = N > 1;
    int missing = 0;
    for (int sz = -half; sz <= half && ringOk; ++sz)
        for (int sx = -half; sx <= half && ringOk; ++sx)
        {
            if (sx == 0 && sz == 0)
                continue;
            Tile& t = tiles[size_t(sz + half) * N + (sx + half)];
            if (!readTile(c->getHeightmapInSector(sx, sz), t))
            {
                ++missing;
                continue;
            }
            if (!ring.map)
                ring = t;
            ringOk = t.columns == ring.columns && t.rows == ring.rows && t.bits == ring.bits &&
                     t.scale.x == ring.scale.x && t.scale.z == ring.scale.z && t.scale.y == ring.scale.y &&
                     std::fabs((t.columns - 1) * t.scale.x - T) < 1e-3f && std::fabs((t.rows - 1) * t.scale.z - T) < 1e-3f &&
                     t.posX == static_cast<int>(sx * T) && t.posZ == static_cast<int>(sz * T);
        }
    const bool primaryCentred = primary.posX == 0 && primary.posZ == 0 &&
                                std::fabs((primary.columns - 1) * primary.scale.x - T) < 1e-3f &&
                                std::fabs((primary.rows - 1) * primary.scale.z - T) < 1e-3f;
    std::vector<uint16_t> ringSamples;
    if (ringOk && ring.map && primaryCentred)
    {
        const int cells = ring.columns - 1;  // per sector
        const int columns = N * cells + 1;
        const int step = (primary.columns - 1) / cells;  // primary samples per ring sample
        const bool exact = step * cells == primary.columns - 1;
        const float unit = unitOf(ring);
        ringSamples.assign(size_t(columns) * columns, 0);
        const int inner0 = half * cells, inner1 = (half + 1) * cells;  // the primary's edges
        for (int R = 0; R < columns; ++R)
            for (int C = 0; C < columns; ++C)
            {
                float metres;
                if (C >= inner0 && C <= inner1 && R >= inner0 && R <= inner1)
                {
                    // Under the primary and on its edges: the primary's heights.
                    const int q = (C - inner0), r = (R - inner0);
                    metres = exact ? sample(primary, q * step, r * step) * primary.scale.y
                                   : primary.map->getHeightInWorldCoords((C - inner0) * ring.scale.x - T / 2,
                                                                         (R - inner0) * ring.scale.z - T / 2);
                }
                else
                {
                    // The tile physics reads at the sample: a boundary belongs to the sector after it.
                    const int sx = std::min(C / cells, N - 1), sz = std::min(R / cells, N - 1);
                    const Tile& t = tiles[size_t(sz) * N + sx];
                    metres = t.map ? sample(t, C - sx * cells, R - sz * cells) * t.scale.y : 0.0f;
                }
                const float u = std::round(metres / unit);
                ringSamples[size_t(R) * columns + C] = static_cast<uint16_t>(std::min(std::max(u, 0.0f), 65535.0f));
            }
        heightfield::RegionDesc q;
        q.originX = q.originZ = -0.5f * T * N;
        q.spacingX = ring.scale.x;
        q.spacingZ = ring.scale.z;
        q.columns = q.rows = static_cast<uint32_t>(columns);
        q.heightScale = unit * 65535.0f;
        q.priority = 0;
        q.split = heightfield::Split::antiDiagonal;
        q.heights = ringSamples.data();
        q.name = "ring";
        regions.push_back(q);
        s.ringSpacing = ring.scale.x;
        if (missing)
            logf("%d ring tiles missing; their samples are 0", missing);
    }
    else if (N > 1)
        logf("the ring's tiles differ in size, scale or placement, or the primary is not centred; the ring is "
             "left out");

    char ringText[96] = "none";
    if (regions.size() > 1)
        std::snprintf(ringText, sizeof(ringText), "%dx%d %d-bit tiles at %g m, merged %ux%u", ring.columns, ring.rows,
                      ring.bits, ring.scale.x, regions[1].columns, regions[1].rows);
    logf("cluster %dx%d of %g m sectors: primary %dx%d %d-bit at %g m, ring %s; sea level %.2f m", N, N, T,
         primary.columns, primary.rows, primary.bits, primary.scale.x, ringText, c->getSeaWaterLevel());
    if (!heightfield::load(regions.data(), static_cast<uint32_t>(regions.size())))
        return;
    s.loaded = true;
    s.primary = primary.map;
    s.tileSize = T;
    s.clusterSize = N;
    s.primarySpacing = primary.scale.x;
    s.primaryHalf = 0.5f * (primary.columns - 1) * primary.scale.x;

    const char* check = std::getenv("BF2_REND_VK_HEIGHTFIELD_CHECK");
    if (check && std::atoi(check) != 0)
        runCheck();
}

void terrainHeightsRelease()
{
    State& s = state();
    if (!s.loaded)
        return;
    heightfield::release();
    s = State();
}

} // namespace retail
} // namespace rendvk
