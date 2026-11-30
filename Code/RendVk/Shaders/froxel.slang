// rend-rewrite M5.8: the froxel grid's lookup (Froxel/Froxel.h), imported by the shaders that walk a
// list binned into it (decal.slang; M6's lights). No entry points of its own.
//
// A pixel's cell is its screen tile and its depth slice (Froxel/Blocks.h, FroxelGrid). The items
// of a list that touch the cell are the set bits of the tile's words ANDed with the slice's, walked
// word by word, lowest bit first: the list's order. Native (README, Rules).
module froxel;

import bindless;

#include "Froxel/Blocks.h"

// The cell of a pixel at `pixel` (the target's pixels, y down) and view depth `depth`.
public struct FroxelCell
{
    public uint tile;
    public uint slice;
};

public uint froxelSliceOf(FroxelGrid g, float depth)
{
    const float s = log2(max(depth, g.depth.x)) * g.tile.z + g.tile.w;
    return uint(clamp(s, 0.0, float(kFroxelSlices - 1)));
}

public FroxelCell froxelCell(FroxelGrid g, float2 pixel, float depth)
{
    const uint2 t = uint2(clamp(pixel * g.tile.xy, float2(0.0, 0.0), float2(kFroxelTilesX - 1, kFroxelTilesY - 1)));
    FroxelCell c;
    c.tile = t.y * kFroxelTilesX + t.x;
    c.slice = froxelSliceOf(g, depth);
    return c;
}

// The words to walk: as many as the list's items need, at most its words.
public uint froxelWords(FroxelList l)
{
    if (l.buffers.x == 0)
        return 0;
    const uint count = g_buffers[l.buffers.z].Load(l.buffers.w);
    return min((count + 31) / 32, l.shape.x);
}

// Word `w` of the items that touch cell `c`: bit b set for item w * 32 + b.
public uint froxelBits(FroxelList l, FroxelCell c, uint w)
{
    const uint words = l.shape.x;
    return g_buffers[l.buffers.x].Load((c.tile * words + w) * 4) & g_buffers[l.buffers.y].Load((c.slice * words + w) * 4);
}
