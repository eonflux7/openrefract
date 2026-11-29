// rend-rewrite M3.8: generated levels of detail.
//
// A mesh's full-detail triangles become a chain of coarser levels when it is imported, with
// meshoptimizer's simplifier (External/meshoptimizer). The mesh is given as ranges of a triangle
// list (its parts: the triangles of one material each, or of one moving part); each range is
// simplified on its own and its open borders stay where they are, so ranges that meet keep meeting
// at every level and no crack opens between them. Simplification only removes vertices from the
// triangles, never moves or adds any, so every level draws the full-detail vertices with all their
// attributes (texture coordinates, tangents, bone weights) and reads the same textures.
//
// Each level records its error: the largest distance, in the mesh's own units, between its surface
// and the full-detail one. The scene draws the coarsest level whose error, projected at the
// instance's distance, stays below a pixel (GpuScene/GpuScene.h).
//
// Nothing here knows retail content (README, Rules). Design: docs/rend-rewrite/ (M3.8).
#ifndef RENDVK_LOD_LOD_H
#define RENDVK_LOD_LOD_H

#include <cstdint>
#include <vector>

namespace rendvk {
namespace lod {

// A triangle list: `indexCount` indices from `firstIndex`, each added to `vertexOffset`.
struct Range
{
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
};

// A mesh to simplify: `rangeCount` ranges of `indices`, whose vertices' positions are three floats
// `positionStride` bytes apart from `positions`, `vertexCount` of them.
struct Input
{
    const float* positions = nullptr;
    uint32_t positionStride = 12;
    uint32_t vertexCount = 0;
    const uint16_t* indices = nullptr;
    const Range* ranges = nullptr;
    uint32_t rangeCount = 0;
    const char* name = nullptr;  // for logs
};

// One generated level: a range for each input range (in the same order, of the indices appended to
// the output), and its error in the mesh's units. A range that could not be reduced further keeps
// its previous level's indices.
struct Level
{
    std::vector<Range> ranges;
    float error = 0.0f;
};

// The chain's shape. Level k aims at `ratio` to the power k of the full-detail triangles; the chain
// ends at `maxLevels`, when a level would keep more than `minReduction` of the one before it, or
// when the level before has no more than `minTriangles` triangles.
struct Options
{
    float ratio = 0.5f;
    float minReduction = 0.85f;
    uint32_t minTriangles = 8;
    uint32_t maxLevels = 6;
};

// Builds the chain of coarser levels (the full-detail level is the input itself, not part of it),
// appending each level's indices to `out`. Indices stay relative to their range's vertex offset, so
// a level's range draws with the same vertex offset as its input range. Returns no levels for a mesh
// that does not simplify, or for an invalid input (logged).
std::vector<Level> generate(const Input& input, std::vector<uint16_t>& out, const Options& options = Options());

// Totals since start-up, for the load log: meshes simplified, levels made, the time spent, and the
// indices of the full-detail ranges and of the levels made from them.
struct Totals
{
    uint32_t meshes = 0;
    uint32_t levels = 0;
    double milliseconds = 0.0;
    uint64_t inputIndices = 0;
    uint64_t levelIndices = 0;
};
Totals totals();

} // namespace lod
} // namespace rendvk

#endif // RENDVK_LOD_LOD_H
