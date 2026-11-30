// rend-rewrite M4.4: the ground's level of detail, a CDLOD quadtree walked on the GPU per view.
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
// (the half grid). The pass writes the view's node list (Blocks.h) with two indexed indirect draws,
// full nodes and quarters, which the terrain's draw reads (M4.5).
//
// The ranges are set from the finest level's spacing and the view's projection: the finest level
// reaches out to where its squares cover kSquarePixels pixels, and at least kRangeToSize times its
// node's side, which keeps neighbouring nodes within one level of each other; each coarser level's
// range is twice the one below.
//
// BF2_REND_VK_GROUND_CHECK=1 runs the same selection on the CPU for each frame and compares it with
// the list read back from the GPU. BF2_REND_VK_GROUND_DEBUG=1 draws the selected nodes' outlines on
// the ground, coloured by level, over everything.
//
// Native (README, Rules): it knows the heightfield only. Not thread-safe: the render thread only.
// Design: docs/rend-rewrite/ (M4.4).
#ifndef RENDVK_GROUND_GROUND_H
#define RENDVK_GROUND_GROUND_H

#include "../Gfx/Device.h"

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

// The views the selection runs for. M4 runs the main view only; M6's shadow cascades add theirs.
enum class ViewSlot : uint32_t
{
    main = 0,
    count
};

// Rebuilds the quadtree when the heightfield's regions changed, then runs the selection for the
// main view `view`, outside a pass. Called by the scene before its pass opens (scene::begin).
void update(gfx::CommandList& cmd, const scene::View& view);

// The node table (Blocks.h, GroundNode), the node count, and a view's node list (Blocks.h), which
// holds `capacity()` items of each kind. Null and 0 while there is no tree.
gfx::Buffer nodeTable();
uint32_t nodeCount();
uint32_t capacity();
gfx::Buffer list(ViewSlot slot);

// Draws the debug view inside the scene pass, when BF2_REND_VK_GROUND_DEBUG is set.
void drawDebug(gfx::CommandList& cmd, const scene::FrameRef& frame);

// Makes the pipelines (scene::prepare) and destroys everything (scene::release).
void prepare();
void release();

} // namespace ground
} // namespace rendvk

#endif // RENDVK_GROUND_GROUND_H
