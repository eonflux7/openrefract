// rend-rewrite M4.4: the ground's quadtree and node lists, written once for C++ and Slang
// (Gfx/ShaderShared.h gives the rules).
//
// The node table is one storage buffer, made when the heightfield loads: one GroundNode per node,
// roots first, every node after its parent. Each view's selection (Shaders/groundpasses.slang,
// csSelect) reads it with a GroundView block and writes a node list: a header with two indexed
// indirect draws (full nodes and quarters) and their items. Shaders/ground.slang reads both.
// Native (README, Rules). Design: docs/rend-rewrite/ (M4.4).
#ifndef RENDVK_GROUND_BLOCKS_H
#define RENDVK_GROUND_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace ground {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::int4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// The most levels a quadtree has, its roots' level 0 included.
RVK_PUBLIC static const uint kGroundMaxLevels = 16;
// GroundNode.links.x of a root.
RVK_PUBLIC static const uint kGroundNoNode = 0xFFFFFFFF;
// GroundNode.links.z of a node that no height region covers whole: it is never drawn.
RVK_PUBLIC static const uint kGroundNoRegion = 0xFFFFFFFF;
// GroundNode.links.w flags: the node has children (it may split); its region's grid squares split
// along the main diagonal (Heightfield/Blocks.h, kSplitMainDiagonal), not the anti-diagonal.
RVK_PUBLIC static const uint kGroundNodeSplits = 1;
RVK_PUBLIC static const uint kGroundNodeMainSplit = 2;

// A node list item's second word: the level whose grid it is drawn with in bits 0 to 7, and
// kGroundItemQuarter for a quarter (a child drawn at its parent's level, with the half grid).
RVK_PUBLIC static const uint kGroundItemQuarter = 0x100;

// A node list's items come in four kinds: full nodes and quarters, each with the anti-diagonal and the
// main-diagonal split. Kind = (quarter ? 2 : 0) + (main split ? 1 : 0).
RVK_PUBLIC static const uint kGroundKinds = 4;
// Since M6.7 each kind is two lists, one indexed indirect draw each: the nodes a listed local light
// reaches (drawn with the local lights), then those none reaches (drawn without them, Scene.h
// kUnlitPass). List = kind + (unlit ? kGroundKinds : 0). Since M6.11 both draw through the lit
// pipeline, in one call (Ground.cpp, draw); nothing needs the split any more, and it can go.
RVK_PUBLIC static const uint kGroundLists = 2 * kGroundKinds;

// A node list's layout, in bytes: the lists' draws (DrawIndexedArgs of 20 bytes, one after another;
// a draw's instance count is its number of items and its first instance its list times the
// capacity), the draw count (kGroundLists), the items dropped past the capacity, the nodes inside the
// view, then the items from kGroundListItems, `capacity` of each list in list order. An item is 8
// bytes: the node and the level word. Item `i` of the whole array is drawn as instance `i`.
RVK_PUBLIC static const uint kGroundListArgs = 0;
RVK_PUBLIC static const uint kGroundArgsBytes = 20;
RVK_PUBLIC static const uint kGroundListDrawCount = 160;
RVK_PUBLIC static const uint kGroundListDropped = 164;
RVK_PUBLIC static const uint kGroundListVisible = 168;
RVK_PUBLIC static const uint kGroundListItems = 176;
RVK_PUBLIC static const uint kGroundItemBytes = 8;

// One node: a square of the ground.
RVK_PUBLIC struct GroundNode
{
    // x, y: the world x and z of its minimum corner; z: its side, metres; w: its grid spacing (the
    // side over the grid's squares)
    RVK_PUBLIC float4 rect;
    // x, y: the lowest and highest ground its subtree draws, metres; z, w unused
    RVK_PUBLIC float4 heights;
    // x: its parent (kGroundNoNode for a root); y: its level; z: the region it reads, the finest
    // that covers it whole (kGroundNoRegion for none); w: kGroundNode* flags
    RVK_PUBLIC uint4 links;
};

// What a view's selection takes.
RVK_PUBLIC struct GroundView
{
    // world space; a point p is inside where dot(p, xyz) + w >= 0 for all six
    RVK_PUBLIC float4 planes[6];
    // xyz: the viewer's position; w unused
    RVK_PUBLIC float4 camera;
    // per level: x the range (a node of the level is drawn only where its box comes nearer than
    // it), y and z the distances over which its vertices morph to the coarser level's grid, w its
    // grid spacing
    RVK_PUBLIC float4 levels[kGroundMaxLevels];
    // x: the node count; y: each list's capacity in items of each kind; z: the level count; w: the
    // grid's squares per side
    RVK_PUBLIC uint4 counts;
};

#ifdef __cplusplus
static_assert(sizeof(GroundNode) == 3 * 16, "GroundNode is 3 rows");
static_assert(sizeof(GroundView) == (6 + 1 + kGroundMaxLevels + 1) * 16, "GroundView is 24 rows");
} // namespace gpu
} // namespace ground
} // namespace rendvk
#endif

#endif // RENDVK_GROUND_BLOCKS_H
