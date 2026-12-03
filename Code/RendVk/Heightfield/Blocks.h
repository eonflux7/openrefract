// rend-rewrite M4.2: the heightfield's region table, written once for C++ and Slang
// (Gfx/ShaderShared.h gives the rules).
//
// The table is one storage buffer (Heightfield.h, table): a header row, then one record per height
// region, in the order the regions were given. Shaders read it through Shaders/heightfield.slang,
// which includes this file. Native (README, Rules). Design: docs/subsystems/renderer/ (M4.2).
#ifndef RENDVK_HEIGHTFIELD_BLOCKS_H
#define RENDVK_HEIGHTFIELD_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace heightfield {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::int4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// HeightRegion.params.y: how a grid square splits into two triangles. The square's corners are
// (c, r), (c + 1, r), (c, r + 1) and (c + 1, r + 1) in samples, columns along x and rows along z.
// The diagonal from (c + 1, r) to (c, r + 1): triangles (c, r), (c + 1, r), (c, r + 1) and
// (c + 1, r + 1), (c + 1, r), (c, r + 1).
RVK_PUBLIC static const uint kSplitAntiDiagonal = 0;
// The diagonal from (c, r) to (c + 1, r + 1): triangles (c, r), (c + 1, r), (c + 1, r + 1) and
// (c, r), (c + 1, r + 1), (c, r + 1).
RVK_PUBLIC static const uint kSplitMainDiagonal = 1;

// The table's first row.
RVK_PUBLIC struct HeightTableHeader
{
    // x: the number of regions; y, z, w unused
    RVK_PUBLIC uint4 counts;
};

// One height region: a grid of samples over a world rectangle. Sample (c, r) lies at world
// x = origin.x + c * spacing.x, z = origin.y + r * spacing.y; the region covers the rectangle from
// sample (0, 0) to sample (columns - 1, rows - 1), edges included.
RVK_PUBLIC struct HeightRegion
{
    // x, y: the world x and z of sample (0, 0); z, w: the reciprocal of the sample spacing along x
    // and z, so (world - origin) * z/w is the position in samples
    RVK_PUBLIC float4 placement;
    // x, y: the sample spacing along x and z, metres; z: the height of a stored 1 (the unorm
    // texel's full scale), metres; w: the height of a stored 0, metres
    RVK_PUBLIC float4 scale;
    // x: the height texture (bindless 2D, r16 unorm, one texel per sample, texel (c, r) is sample
    // (c, r)); y: the normal texture (bindless 2D, rg16 float: the unit normal's x and z, its y
    // positive), the same size; z: columns; w: rows
    RVK_PUBLIC uint4 textures;
    // x: the priority (where regions overlap, a higher one is the finer ground); y: kSplit*; z, w
    // unused
    RVK_PUBLIC int4 params;
};

#ifdef __cplusplus
static_assert(sizeof(HeightTableHeader) == 16, "HeightTableHeader is 1 row");
static_assert(sizeof(HeightRegion) == 4 * 16, "HeightRegion is 4 rows");
} // namespace gpu
} // namespace heightfield
} // namespace rendvk
#endif

#endif // RENDVK_HEIGHTFIELD_BLOCKS_H
