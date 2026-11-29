// rend-rewrite M3.8: generated levels of detail; see Lod.h.
#include "Lod.h"

#include "../External/meshoptimizer/meshoptimizer.h"

#include <algorithm>
#include <chrono>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace rendvk {
namespace lod {

namespace {

Totals g_totals;

// One range while its levels are made: the vertices its indices reach (from `base` on, `count` of
// them) and its current level as indices relative to `base`.
struct Work
{
    uint32_t base = 0;
    uint32_t count = 0;
    std::vector<unsigned int> current;
    std::vector<unsigned char> lock;  // per vertex of the window: locked where another range meets it
    float error = 0.0f;
    uint32_t fullIndices = 0;
};

// A position's bits, for finding where ranges meet.
struct Key
{
    uint32_t v[3];
    bool operator==(const Key& o) const { return v[0] == o.v[0] && v[1] == o.v[1] && v[2] == o.v[2]; }
};
struct KeyHash
{
    size_t operator()(const Key& k) const { return (k.v[0] * 73856093u) ^ (k.v[1] * 19349663u) ^ (k.v[2] * 83492791u); }
};

Key keyOf(const char* bytes, uint32_t stride, uint32_t vertex)
{
    Key k;
    std::memcpy(k.v, bytes + size_t(vertex) * stride, sizeof(k.v));
    return k;
}

void logf(const char* name, const char* why)
{
    std::fprintf(stderr, "[rend-vk] lod: %s not simplified: %s\n", name ? name : "?", why);
    std::fflush(stderr);
}

} // namespace

std::vector<Level> generate(const Input& input, std::vector<uint16_t>& out, const Options& options)
{
    std::vector<Level> levels;
    if (!input.positions || !input.indices || !input.ranges || !input.rangeCount || input.positionStride < 12)
    {
        logf(input.name, "no positions, indices or ranges");
        return levels;
    }
    const auto start = std::chrono::steady_clock::now();

    // Each range's vertex window and full-detail triangles.
    std::vector<Work> work(input.rangeCount);
    uint64_t fullTotal = 0;
    for (uint32_t r = 0; r < input.rangeCount; ++r)
    {
        const Range& range = input.ranges[r];
        Work& w = work[r];
        const uint32_t triangles = range.indexCount / 3;
        w.fullIndices = triangles * 3;
        if (!w.fullIndices)
            continue;
        const uint16_t* const indices = input.indices + range.firstIndex;
        const uint16_t lo = *std::min_element(indices, indices + w.fullIndices);
        const uint16_t hi = *std::max_element(indices, indices + w.fullIndices);
        if (range.vertexOffset < 0 || uint64_t(range.vertexOffset) + hi >= input.vertexCount)
        {
            logf(input.name, "a range reaches past the vertices");
            return levels;
        }
        w.base = uint32_t(range.vertexOffset) + lo;
        w.count = uint32_t(hi - lo) + 1;
        w.current.resize(w.fullIndices);
        for (uint32_t i = 0; i < w.fullIndices; ++i)
            w.current[i] = indices[i] - lo;
        fullTotal += w.fullIndices;
    }

    // Vertices at a position that another range also uses are locked, so ranges keep meeting; a
    // range's own open borders may move, and small disconnected pieces may go (meshoptimizer's
    // prune) once the error allows: retail meshes are mostly separate panels and boxes, which
    // otherwise barely simplify.
    const char* const bytes = reinterpret_cast<const char*>(input.positions);
    {
        constexpr uint32_t kShared = ~0u;
        std::unordered_map<Key, uint32_t, KeyHash> owner;  // position -> its range, or kShared
        for (uint32_t r = 0; r < input.rangeCount; ++r)
            for (unsigned int i : work[r].current)
            {
                const auto it = owner.emplace(keyOf(bytes, input.positionStride, work[r].base + i), r).first;
                if (it->second != r)
                    it->second = kShared;
            }
        for (uint32_t r = 0; r < input.rangeCount; ++r)
        {
            Work& w = work[r];
            if (w.current.empty())
                continue;
            w.lock.assign(w.count, 0);
            for (unsigned int i : w.current)
                if (owner[keyOf(bytes, input.positionStride, w.base + i)] == kShared)
                    w.lock[i] = meshopt_SimplifyVertex_Lock;
        }
    }
    uint64_t previousTotal = fullTotal;
    double target = 1.0;
    std::vector<unsigned int> simplified;
    std::vector<unsigned int> ordered;
    for (uint32_t k = 1; k <= options.maxLevels && previousTotal / 3 > options.minTriangles; ++k)
    {
        target *= options.ratio;
        std::vector<std::vector<unsigned int>> next(input.rangeCount);
        std::vector<float> nextError(input.rangeCount, 0.0f);
        uint64_t total = 0;
        for (uint32_t r = 0; r < input.rangeCount; ++r)
        {
            Work& w = work[r];
            nextError[r] = w.error;
            if (w.current.empty())
                continue;
            const size_t wanted = std::max<size_t>(3, size_t(double(w.fullIndices) * target) / 3 * 3);
            next[r] = w.current;
            if (wanted < w.current.size())
            {
                // From the level before, its error added: the chain's errors only grow, and each
                // simplification starts from fewer triangles.
                simplified.resize(w.current.size());
                float error = 0.0f;
                const float* const positions = reinterpret_cast<const float*>(bytes + size_t(w.base) * input.positionStride);
                const size_t made = meshopt_simplifyWithAttributes(
                    simplified.data(), w.current.data(), w.current.size(), positions, w.count, input.positionStride,
                    nullptr, 0, nullptr, 0, w.lock.data(), wanted, FLT_MAX, meshopt_SimplifyErrorAbsolute | meshopt_SimplifyPrune, &error);
                if (made && made < w.current.size())
                {
                    ordered.resize(made);
                    meshopt_optimizeVertexCache(ordered.data(), simplified.data(), made, w.count);
                    next[r].assign(ordered.begin(), ordered.end());
                    nextError[r] = w.error + error;
                }
            }
            total += next[r].size();
        }
        if (double(total) > double(options.minReduction) * double(previousTotal))
            break;

        Level level;
        level.ranges.resize(input.rangeCount);
        for (uint32_t r = 0; r < input.rangeCount; ++r)
        {
            Work& w = work[r];
            const Range& in = input.ranges[r];
            Range& range = level.ranges[r];
            range.vertexOffset = in.vertexOffset;
            range.firstIndex = static_cast<uint32_t>(out.size());
            range.indexCount = static_cast<uint32_t>(next[r].size());
            const uint32_t lo = w.base - uint32_t(in.vertexOffset);
            for (unsigned int i : next[r])
                out.push_back(static_cast<uint16_t>(i + lo));
            w.current.swap(next[r]);
            w.error = nextError[r];
            level.error = std::max(level.error, w.error);
        }
        levels.push_back(level);
        g_totals.levelIndices += total;
        previousTotal = total;
    }

    if (!levels.empty())
    {
        g_totals.meshes += 1;
        g_totals.levels += static_cast<uint32_t>(levels.size());
        g_totals.inputIndices += fullTotal;
    }
    g_totals.milliseconds += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return levels;
}

Totals totals()
{
    return g_totals;
}

} // namespace lod
} // namespace rendvk
