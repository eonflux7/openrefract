// rend-rewrite M4.4, M4.5: the ground's node table and node lists (Ground/Blocks.h) for the passes
// that read them: the selection and its debug view (groundpasses.slang), and the ground's draw and
// its check (grounddraw.slang). Since M4.5 also the placement of a drawn vertex, which the draw and
// the check share. No entry points of its own. Native (README, Rules).
module ground;

import bindless;
import heightfield;

#include "Ground/Blocks.h"

public GroundNode loadGroundNode(uint nodes, uint node)
{
    return g_buffers[nodes].Load<GroundNode>(node * 48);
}

public GroundView loadGroundView(uint buffer, uint offset)
{
    return g_buffers[buffer].Load<GroundView>(offset);
}

// The kind of an item (Blocks.h): full or quarter, and the node's split.
public uint groundKind(bool quarter, bool mainSplit)
{
    return (quarter ? 2u : 0u) + (mainSplit ? 1u : 0u);
}

// The number of items of kind `kind` in a node list, at most `capacity`.
public uint groundListCount(uint list, uint kind, uint capacity)
{
    return min(g_buffers[list].Load(kGroundListArgs + kind * kGroundArgsBytes + 4), capacity);
}

// Item `index` of the whole item array (kind times capacity plus the index within the kind): x the
// node, y its level word (kGroundItemQuarter and the level whose grid it is drawn with).
public uint2 loadGroundItem(uint list, uint index)
{
    return g_buffers[list].Load2(kGroundListItems + index * kGroundItemBytes);
}

// ---- Placement (M4.5) ----

// The ground at a world point: the height of the covering region of highest priority (the first in
// the table on a tie), and that region's index in `region` (-1 where none covers it; the height is
// then 0).
public float groundHeight(uint table, float2 xz, out int region)
{
    region = -1;
    int bestPriority = 0;
    float height = 0.0;
    const uint count = heightRegionCount(table);
    for (uint i = 0; i < count; ++i)
    {
        const HeightRegion r = loadHeightRegion(table, i);
        if (regionCovers(r, xz) && (region < 0 || r.params.x > bestPriority))
        {
            region = int(i);
            bestPriority = r.params.x;
            height = regionHeight(r, xz);
        }
    }
    return height;
}

public float groundHeight(uint table, float2 xz)
{
    int region;
    return groundHeight(table, xz, region);
}

// The spacing of the covering region of highest priority at `xz` (the larger of its two), 0 where
// none covers it.
float groundSpacing(uint table, float2 xz)
{
    int region;
    groundHeight(table, xz, region);
    if (region < 0)
        return 0.0;
    const HeightRegion r = loadHeightRegion(table, uint(region));
    return max(r.scale.x, r.scale.y);
}

// How far a vertex of level `level` at distance `d` has morphed to the coarser level's grid.
public float groundMorph(GroundView v, uint level, float d)
{
    const float4 l = v.levels[level];
    return l.z > l.y ? saturate((d - l.y) / (l.z - l.y)) : 0.0;
}

// The move of grid vertex `g` (in squares of its node's grid) when fully morphed, so that the grid
// with every vertex moved is the grid of the next coarser level with the same split: an odd column
// moves one square back along x, an odd row one along z; where both are odd, the vertex lies on the
// coarser square's diagonal and moves along it (to the coarser square's corner at (-1, +1) with the
// anti-diagonal split, (-1, -1) with the main diagonal).
public int2 groundMorphMove(int2 g, bool mainSplit)
{
    const bool oddX = (g.x & 1) != 0, oddZ = (g.y & 1) != 0;
    if (oddX && oddZ)
        return int2(-1, mainSplit ? -1 : 1);
    return int2(oddX ? -1 : 0, oddZ ? -1 : 0);
}

// The level whose grid spacing is `spacing`, or -1 if none is.
int levelOfSpacing(GroundView v, float spacing)
{
    for (uint l = 0; l < v.counts.z; ++l)
        if (abs(v.levels[l].w - spacing) <= spacing * 1e-3)
            return int(l);
    return -1;
}

// The point of the edge at `along` (axis 0: the edge runs along x at z = `across`; 1: along z).
float2 edgePoint(uint axis, float across, float along)
{
    return axis == 0 ? float2(along, across) : float2(across, along);
}

// Where the coarser side's vertex i of an edge lies along it once morphed: an odd one moves back by
// its morph, as far as its distance (at its unmorphed point, at the ground's height) says.
float coarseVertexAlong(GroundView v, uint table, uint axis, float across, float origin, float spacing, uint level,
                        float i)
{
    const float at = origin + i * spacing;
    if ((int(i) & 1) == 0)
        return at;
    const float2 xz = edgePoint(axis, across, at);
    const float d = length(float3(xz.x, groundHeight(table, xz), xz.y) - v.camera.xyz);
    return at - groundMorph(v, level, d) * spacing;
}

// The ground the coarser side draws along a region edge at `t`: the edge runs along `axis` at
// `across`, with the coarser side's vertices at `origin` + i * spacing along it, of level `level`.
// The height lies on the line between the two of its vertices around `t` once morphed, each at the
// height of the ground under it, as the coarser side's own vertices take it.
float coarseEdgeHeight(GroundView v, uint table, uint axis, float across, float origin, float spacing, uint level,
                       float t)
{
    const float m = floor((t - origin) / spacing);
    float a, b;
    if ((int(m) & 1) != 0)
    {
        // m odd: it morphed back, so t lies between it and the even m + 1.
        a = coarseVertexAlong(v, table, axis, across, origin, spacing, level, m);
        b = origin + (m + 1.0) * spacing;
    }
    else
    {
        // m even: t lies before the odd m + 1 once morphed, or after it, before m + 2.
        const float odd = coarseVertexAlong(v, table, axis, across, origin, spacing, level, m + 1.0);
        if (t <= odd)
        {
            a = origin + m * spacing;
            b = odd;
        }
        else
        {
            a = odd;
            b = origin + (m + 2.0) * spacing;
        }
    }
    const float ha = groundHeight(table, edgePoint(axis, across, a));
    const float hb = groundHeight(table, edgePoint(axis, across, b));
    return b > a ? lerp(ha, hb, saturate((t - a) / (b - a))) : ha;
}

// A drawn vertex of the ground.
public struct GroundVertex
{
    public float3 world;
    public float morph;      // how far it morphed to the coarser grid
    public bool snapped;     // placed on a coarser region's edge (the edge rule)
    public uint region;      // the item's node's region
};

// Places vertex `vertex` (column + row * (kGridSquares + 1)) of item `item` (Blocks.h) for view `v`:
// on the node's grid (the half grid at the parent's level for a quarter), morphed to the coarser
// level's grid by its distance, at the height of the ground (the covering region of highest
// priority, so on a region edge the finer side's heights). On the edge of a node whose neighbour
// across is a coarser region, the vertex lies on that region's edge as its own nodes draw it, so
// regions meet without cracks (decision 4 of M4).
public GroundVertex placeGroundVertex(GroundView v, uint nodes, uint table, uint2 item, uint vertex)
{
    const GroundNode n = loadGroundNode(nodes, item.x);
    const uint level = item.y & 0xFF;
    const bool quarter = (item.y & kGroundItemQuarter) != 0;
    const bool mainSplit = (n.links.w & kGroundNodeMainSplit) != 0;
    const uint squares = quarter ? v.counts.w / 2 : v.counts.w;
    const float spacing = v.levels[level].w;
    const int2 g = int2(vertex % (v.counts.w + 1), vertex / (v.counts.w + 1));

    GroundVertex o;
    o.region = n.links.z;
    o.snapped = false;
    const float2 base = n.rect.xy + float2(g) * spacing;
    const float h0 = groundHeight(table, base);
    const float d = length(float3(base.x, h0, base.y) - v.camera.xyz);
    o.morph = groundMorph(v, level, d);
    float2 xz = base + float2(groundMorphMove(g, mainSplit)) * (o.morph * spacing);
    float y = groundHeight(table, xz);

    // The edge rule: on the node's edge, the region across, if coarser than this grid.
    const bool onX0 = g.x == 0, onX1 = g.x == int(squares), onZ0 = g.y == 0, onZ1 = g.y == int(squares);
    if (onX0 || onX1 || onZ0 || onZ1)
    {
        const float2 rootOrigin = loadGroundNode(nodes, 0).rect.xy;
        // An edge along z (x fixed) is tested first, then one along x.
        for (uint e = 0; e < 2 && !o.snapped; ++e)
        {
            const bool alongZ = e == 0;
            if (alongZ ? !(onX0 || onX1) : !(onZ0 || onZ1))
                continue;
            const float2 outward = alongZ ? float2(onX0 ? -1.0 : 1.0, 0.0) : float2(0.0, onZ0 ? -1.0 : 1.0);
            const float coarse = groundSpacing(table, base + outward * (spacing * 0.5));
            if (!(coarse > spacing * (1.0 + 1e-3)))
                continue;
            const int coarseLevel = levelOfSpacing(v, coarse);
            if (coarseLevel < 0)
                continue;
            const uint axis = alongZ ? 1u : 0u;
            y = coarseEdgeHeight(v, table, axis, alongZ ? base.x : base.y, alongZ ? rootOrigin.y : rootOrigin.x,
                                 coarse, uint(coarseLevel), alongZ ? xz.y : xz.x);
            o.snapped = true;
        }
    }
    o.world = float3(xz.x, y, xz.y);
    return o;
}
