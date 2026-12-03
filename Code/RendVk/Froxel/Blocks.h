// rend-rewrite M5.8: the froxel grid's blocks, written once for C++ and Slang (Gfx/ShaderShared.h
// gives the rules).
//
// FroxelGrid is how a pixel finds its cell in a view's grid (the frame constants carry the camera's,
// Shaders/frame.slang); FroxelList is one list of items binned into it (Shaders/froxel.slang reads
// both); FroxelBounds is an item's bounds as its producer writes them for the binning
// (Shaders/froxelbin.slang). Native (README, Rules). Design: docs/subsystems/renderer/ (M5.8).
#ifndef RENDVK_FROXEL_BLOCKS_H
#define RENDVK_FROXEL_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace froxel {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// The grid: the view cut into kFroxelTilesX by kFroxelTilesY screen tiles and kFroxelSlices depth
// slices, spaced evenly in the logarithm of the view depth from the near plane to the view's range.
RVK_PUBLIC static const uint kFroxelTilesX = 32;
RVK_PUBLIC static const uint kFroxelTilesY = 18;
RVK_PUBLIC static const uint kFroxelSlices = 48;

// A view's grid. Pixel (x, y) is in tile (x * tile.x, y * tile.y); view depth d in slice
// log2(d) * tile.z + tile.w, both floored and clamped to the grid.
RVK_PUBLIC struct FroxelGrid
{
    RVK_PUBLIC float4 tile;  // x, y: tiles per pixel; z: slices per doubling of depth; w: the offset
    RVK_PUBLIC float4 depth; // x: the near plane, y: the range; zw unused
};

// One list binned into a grid: for each tile and each slice a bit per item, `words` words each.
// An item touches the cells whose tile bit and slice bit are both set: the tiles its bounds cover on
// screen, by the slices their depths cover. Items keep their producer's order, so a pixel walks
// them in that order.
RVK_PUBLIC struct FroxelList
{
    // x: the tiles' words (bindless buffer), tile t's from word t * words; y: the slices' words,
    // likewise; z: the buffer of the item count, w: its byte offset. x 0: no list.
    RVK_PUBLIC uint4 buffers;
    RVK_PUBLIC uint4 shape;  // x: words per tile and per slice (the capacity / 32); yzw unused
};

// An item's bounds: an oriented box, its centre and its three half axes, in world space.
RVK_PUBLIC struct FroxelBounds
{
    RVK_PUBLIC float4 centre;
    RVK_PUBLIC float4 axisX;
    RVK_PUBLIC float4 axisY;
    RVK_PUBLIC float4 axisZ;
};

#ifdef __cplusplus
static_assert(sizeof(FroxelGrid) == 32, "FroxelGrid rows");
static_assert(sizeof(FroxelList) == 32, "FroxelList rows");
static_assert(sizeof(FroxelBounds) == 64, "FroxelBounds rows");
} // namespace gpu
} // namespace froxel
} // namespace rendvk
#endif

#endif // RENDVK_FROXEL_BLOCKS_H
