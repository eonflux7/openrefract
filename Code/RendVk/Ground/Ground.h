// rend-rewrite M4.4, M4.5: the ground's level of detail, a CDLOD quadtree walked on the GPU per
// view, and the ground drawn from it.
//
// The quadtree covers the heightfield's regions (Heightfield/Heightfield.h). Its roots are a
// uniform grid; each node is a square drawn with a grid of kGridSquares by kGridSquares squares, so
// its spacing halves with each level. A node reads the finest region that covers it whole, and it
// splits only while its spacing is coarser than the finest region that overlaps it, so near the
// viewer the nodes reach each region's own resolution and a coarse region is not tessellated past
// its data. The tree, with each subtree's height range, is built on the CPU when the regions change.
//
// Each frame a compute pass per view (csSelect, Shaders/groundpasses.slang) picks the nodes to draw,
// one thread per node: a node is drawn when it is inside the view, every ancestor splits and it does
// not. A node splits when its box comes nearer the viewer than the next level's range; a child that
// stays outside its own level's range is drawn by its parent as a quarter, at the parent's spacing
// (the half grid). The pass writes the view's node list (Blocks.h) with four indexed indirect draws:
// full nodes and quarters, each with either of the two triangle splits a region can have. Since M6.7
// each is two lists: in the main view, the nodes a listed local light reaches (scene::lightReach)
// and those none reaches, which the draw shades with a pipeline that leaves the light walk out.
//
// The draw (M4.5, draw) draws the main view's list with one shared grid mesh, every item an
// instance: the vertex shader places each vertex on its node's grid, morphs it towards the coarser
// level's grid by its distance (so that a fully morphed grid is the coarser grid with the same
// split) and gives it the height of the ground, the covering region of highest priority, so that at
// a node's own region spacing, unmorphed, the drawn ground is the region's. Where a node borders a
// coarser region, its edge vertices lie on the coarser side's edge as that side draws it (the edge
// rule, decision 4 of M4), so regions meet without cracks. Each pixel shades the terrain surface its
// region names (setSurface) with the region's normals at the mip its footprint chooses; the
// surface's layer fade takes the view distance over the view's zoom.
//
// The ranges are set from the finest level's spacing and the view's projection: the finest level
// reaches out to where its squares cover kSquarePixels pixels, and at least kRangeToSize times its
// node's side, which keeps neighbouring nodes within one level of each other; each coarser level's
// range is twice the one below.
//
// BF2_REND_VK_GROUND_CHECK=1 runs the same selection on the CPU for each frame and compares it with
// the list read back from the GPU; it also reads back the placed vertices of each frame's items and
// compares the unmorphed ones, and the triangles of unmorphed squares at their region's spacing,
// with the ground, and each item's edges with the items across them. BF2_REND_VK_GROUND_DEBUG=1 draws the selected nodes' outlines on
// the ground, coloured by level, over everything.
//
// Native (README, Rules): it knows the heightfield only. Not thread-safe: the render thread only.
// Design: docs/rend-rewrite/ (M4.4).
#ifndef RENDVK_GROUND_GROUND_H
#define RENDVK_GROUND_GROUND_H

#include "../Gfx/Device.h"
#include "../Material/Material.h"

#include <cstdint>

namespace rendvk {
namespace scene {
struct FrameRef;
struct View;
}
namespace ground {

// The squares per side of a node's grid.
constexpr uint32_t kGridSquares = 32;
// The finest level's squares cover this many pixels at its range.
constexpr float kSquarePixels = 4.0f;
// A level's range is at least this many times its node's side.
constexpr float kRangeToSize = 4.0f;
// A level's vertices start to morph this far from the next finer level's range to its own.
constexpr float kMorphStart = 0.66f;

// The main view's slot. The depth views (M6.5, Scene/DepthViews.h) have their own selections, by
// their index (drawDepth).
enum class ViewSlot : uint32_t
{
    main = 0,
    count
};

// Rebuilds the quadtree when the heightfield's regions changed, then runs the selection for the
// main view `view` and for each of `depthCount` depth views (at most scene::kMaxDepthViews), outside
// a pass. A depth view's selection takes the nodes inside its own frustum but splits them by their
// distance from the main view's camera with the main view's ranges, so it draws the ground as the
// main view does where both see it (M6.5). Called by the scene before its pass opens (scene::begin).
void update(gfx::CommandList& cmd, const scene::View& view, const scene::View* depthViews = nullptr,
            uint32_t depthCount = 0);

// Destroys the quadtree and the views' node lists now, when the heightfield's regions were
// released, instead of at the next update (which may be many frames later, after a level unload).
// The next update builds a tree again if there are regions then (M4.7).
void releaseTree();

// The node table (Blocks.h, GroundNode), the node count, and a view's node list (Blocks.h), which
// holds `capacity()` items of each kind. Null and 0 while there is no tree.
gfx::Buffer nodeTable();
uint32_t nodeCount();
uint32_t capacity();
gfx::Buffer list(ViewSlot slot);

// The terrain surface (Material/TerrainSurface.h) the ground of height region `region` is drawn
// with; a region without one is drawn with another region's, logged. The owner keeps the instance
// alive while it is set, and sets it again when it makes a new one.
void setSurface(uint32_t region, material::Instance surface);

// Draws the main view's ground into the open scene pass with the frame's constants, with the view's
// magnification `zoom` (1 unmagnified), which the layer fade divides the view distance by. Nothing
// is drawn until the selection has run this frame.
void draw(gfx::CommandList& cmd, const scene::FrameRef& frame, float zoom);

// Draws depth view `view`'s ground (update's order) into the depth pass open on `cmd` with the view's
// frame constants (scene::viewFrame): its depth alone (Scene.h, kDepthViewFormat), back faces culled
// (M6.5). Nothing is drawn until the selection has run for it this frame.
void drawDepth(gfx::CommandList& cmd, uint32_t view, const scene::FrameRef& frame);

// Draws the debug view inside the scene pass, when BF2_REND_VK_GROUND_DEBUG is set.
void drawDebug(gfx::CommandList& cmd, const scene::FrameRef& frame);

// Makes the pipelines (scene::prepare) and destroys everything (scene::release).
void prepare();
void release();

} // namespace ground
} // namespace rendvk

#endif // RENDVK_GROUND_GROUND_H
