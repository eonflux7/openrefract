// rend-rewrite M3.8: generated levels of detail; see Lod.h.
#include "Lod.h"

#include "../External/meshoptimizer/meshoptimizer.h"

#include <algorithm>
#include <chrono>
#include <cfloat>
#include <cstdio>
#include <cmath>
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

namespace {

// A connected piece of a range: its triangles (as their first index in the range), the area they
// cover and their vertices' centre.
struct Card
{
    std::vector<uint32_t> triangles;
    float centre[3] = {0.0f, 0.0f, 0.0f};
    float radius = 0.0f;
    double area = 0.0;
    uint32_t hash = 0;
};

uint32_t findRoot(std::vector<uint32_t>& parent, uint32_t v)
{
    while (parent[v] != v)
    {
        parent[v] = parent[parent[v]];
        v = parent[v];
    }
    return v;
}

uint32_t mixHash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

} // namespace

Cards thinCards(const Input& input, const CardOptions& options)
{
    Cards out;
    if (!input.positions || !input.indices || !input.ranges || !input.rangeCount || input.positionStride < 12)
    {
        logf(input.name, "no positions, indices or ranges for its cards");
        return out;
    }
    const auto start = std::chrono::steady_clock::now();
    const char* const bytes = reinterpret_cast<const char*>(input.positions);
    auto position = [&](uint32_t v) { return reinterpret_cast<const float*>(bytes + size_t(v) * input.positionStride); };

    // Each range's cards, kept in the hash order.
    std::vector<std::vector<Card>> cards(input.rangeCount);
    std::vector<double> totalArea(input.rangeCount, 0.0);
    std::vector<float> radii;
    std::vector<uint32_t> rangeLevels(input.rangeCount, 0);
    out.thinned.assign(input.rangeCount, false);
    uint32_t chain = 0;
    for (uint32_t r = 0; r < input.rangeCount; ++r)
    {
        const Range& range = input.ranges[r];
        const uint32_t triangles = range.indexCount / 3;
        if (triangles == 0)
            continue;
        const uint16_t* const indices = input.indices + range.firstIndex;
        const uint16_t lo = *std::min_element(indices, indices + triangles * 3);
        const uint16_t hi = *std::max_element(indices, indices + triangles * 3);
        if (range.vertexOffset < 0 || uint64_t(range.vertexOffset) + hi >= input.vertexCount)
        {
            logf(input.name, "a range of cards reaches past the vertices");
            return Cards();
        }
        std::vector<uint32_t> parent(uint32_t(hi - lo) + 1);
        for (uint32_t v = 0; v < parent.size(); ++v)
            parent[v] = v;
        for (uint32_t t = 0; t < triangles; ++t)
        {
            const uint32_t a = findRoot(parent, indices[t * 3] - lo);
            for (int k = 1; k < 3; ++k)
            {
                const uint32_t b = findRoot(parent, indices[t * 3 + k] - lo);
                if (a != b)
                    parent[b] = a;
            }
        }
        std::unordered_map<uint32_t, uint32_t> cardOf;  // root -> card
        std::vector<Card>& list = cards[r];
        for (uint32_t t = 0; t < triangles; ++t)
        {
            const uint32_t root = findRoot(parent, indices[t * 3] - lo);
            const auto it = cardOf.emplace(root, uint32_t(list.size())).first;
            if (it->second == list.size())
                list.emplace_back();
            Card& card = list[it->second];
            card.triangles.push_back(t * 3);
            const float* p[3];
            for (int k = 0; k < 3; ++k)
                p[k] = position(uint32_t(range.vertexOffset) + indices[t * 3 + k]);
            const double e1[3] = {double(p[1][0]) - p[0][0], double(p[1][1]) - p[0][1], double(p[1][2]) - p[0][2]};
            const double e2[3] = {double(p[2][0]) - p[0][0], double(p[2][1]) - p[0][1], double(p[2][2]) - p[0][2]};
            const double c[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            card.area += 0.5 * std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
        }
        if (list.size() < options.minCards)
        {
            list.clear();
            continue;
        }
        for (uint32_t i = 0; i < list.size(); ++i)
        {
            Card& card = list[i];
            // The centre of the card's distinct vertices, and the farthest of them from it.
            std::vector<uint32_t> vertices;
            for (uint32_t t : card.triangles)
                for (int k = 0; k < 3; ++k)
                    vertices.push_back(indices[t + k]);
            std::sort(vertices.begin(), vertices.end());
            vertices.erase(std::unique(vertices.begin(), vertices.end()), vertices.end());
            double sum[3] = {0.0, 0.0, 0.0};
            for (uint32_t v : vertices)
                for (int k = 0; k < 3; ++k)
                    sum[k] += position(uint32_t(range.vertexOffset) + v)[k];
            for (int k = 0; k < 3; ++k)
                card.centre[k] = float(sum[k] / double(vertices.size()));
            for (uint32_t v : vertices)
            {
                const float* q = position(uint32_t(range.vertexOffset) + v);
                const float d[3] = {q[0] - card.centre[0], q[1] - card.centre[1], q[2] - card.centre[2]};
                card.radius = std::max(card.radius, std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]));
            }
            card.hash = mixHash(card.triangles.front() * 2654435761u + r);
            totalArea[r] += card.area;
            radii.push_back(card.radius);
        }
        std::sort(list.begin(), list.end(), [](const Card& a, const Card& b) { return a.hash < b.hash; });
        out.thinned[r] = true;
        out.cards += static_cast<uint32_t>(list.size());
        uint32_t levels = 0;
        double kept = double(list.size());
        while (levels < options.maxLevels)
        {
            kept *= options.keep;
            if (kept < double(options.minCards))
                break;
            ++levels;
        }
        rangeLevels[r] = levels;
        chain = std::max(chain, levels);
    }
    if (chain == 0 || radii.empty())
        return Cards();
    std::nth_element(radii.begin(), radii.begin() + radii.size() / 2, radii.end());
    const float medianRadius = radii[radii.size() / 2];

    out.levels.resize(chain);
    for (uint32_t k = 0; k < chain; ++k)
    {
        CardLevel& level = out.levels[k];
        level.ranges.resize(input.rangeCount);
        for (uint32_t r = 0; r < input.rangeCount; ++r)
        {
            const std::vector<Card>& list = cards[r];
            if (list.empty() || rangeLevels[r] == 0)
                continue;
            if (k >= rangeLevels[r])
            {
                // The range's chain is shorter: its last level repeats.
                level.ranges[r] = out.levels[k - 1].ranges[r];
                continue;
            }
            const double share = std::pow(double(options.keep), double(k + 1));
            const size_t count = std::min(list.size(), std::max<size_t>(1, size_t(double(list.size()) * share + 0.5)));
            double keptArea = 0.0;
            for (size_t i = 0; i < count; ++i)
                keptArea += list[i].area;
            const float scale = keptArea > 0.0 ? float(std::sqrt(totalArea[r] / keptArea)) : 1.0f;
            level.error = std::max(level.error, medianRadius * (scale - 1.0f));

            const Range& in = input.ranges[r];
            const uint16_t* const indices = input.indices + in.firstIndex;
            Range& made = level.ranges[r];
            made.vertexOffset = static_cast<int32_t>(out.sources.size());
            made.firstIndex = static_cast<uint32_t>(out.indices.size());
            std::unordered_map<uint16_t, uint16_t> local;
            bool full = false;
            for (size_t i = 0; i < count && !full; ++i)
            {
                const Card& card = list[i];
                for (uint32_t t : card.triangles)
                    for (int c = 0; c < 3; ++c)
                    {
                        const uint16_t v = indices[t + c];
                        auto it = local.find(v);
                        if (it == local.end())
                        {
                            if (local.size() >= 0xFFFF)
                            {
                                full = true;
                                break;
                            }
                            it = local.emplace(v, uint16_t(local.size())).first;
                            const uint32_t source = uint32_t(in.vertexOffset) + v;
                            out.sources.push_back(source);
                            const float* q = position(source);
                            for (int a = 0; a < 3; ++a)
                                out.positions.push_back(card.centre[a] + (q[a] - card.centre[a]) * scale);
                        }
                        out.indices.push_back(it->second);
                    }
            }
            made.indexCount = static_cast<uint32_t>(out.indices.size()) - made.firstIndex;
            made.indexCount -= made.indexCount % 3;
            out.indices.resize(made.firstIndex + made.indexCount);
        }
        // Errors only grow along the chain.
        if (k > 0)
            level.error = std::max(level.error, out.levels[k - 1].error);
    }
    g_totals.milliseconds += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return out;
}

Totals totals()
{
    return g_totals;
}

} // namespace lod
} // namespace rendvk
