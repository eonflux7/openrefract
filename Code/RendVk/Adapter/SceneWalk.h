// rend-rewrite M5.2, M5.3: where the GPU scene's changes come from. Retail layer (README, Rules).
// Design: docs/subsystems/renderer/ (M5.2, M5.3).
//
// The scene draws every registered instance until it is hidden or removed (GpuScene/GpuScene.h), so
// the retail layer hands it each geometry's state whether the camera sees it or not. The engine's
// walk visits only what is in the camera's frustum and past its distance cull, so it is not the
// source: at the end of the adapter's deferred pass, sceneWalk syncs object trees from their roots
// in the object manager's grids, handing each geometry over through its type's sync. An object is
// drawn only while it and every object above it are enabled and visible, as the engine's walk
// prunes its trees. Objects the engine's walk did not visit get the transform push it would have
// made (without the decal call), so their geometries see their current matrices. Soldiers, vehicles,
// the objects below them and every skinned mesh are culled by retail's distance cull converted into
// the scene's terms (gpuscene::Cull), with the constants the engine's walk used; static and bundled
// meshes elsewhere by the scene's own cull by pixels on screen, up to the view's range (M6.11).
//
// Since M5.3 the walk syncs only the trees that can change each frame: those holding an object of
// the object manager's update lists (whose simulation or per-frame update runs), those the engine's
// walk visited (it just changed their levels and visual state), and the next frame those that were
// dynamic or whose sync changed the scene (parked vehicles move parts outside the update lists, and
// a root that left the lists is synced once more). Every other root is re-synced by a sweep, a share each frame so that each
// is reached within 32 frames, which catches changes made from outside (a game mode moving a
// static, a flag set by script) with that delay. Each instance keeps the verdict of the last sync
// that reached it: a synced root's instances that its sync no longer showed are hidden. Changed
// cull constants, and new roots found when the sweep's list is refreshed, are synced at once.
// BF2_REND_VK_WALK_CHECK=1 runs the full walk after the split one as a dry run of the scene and
// logs every object whose hand-over would still have differed after the sweep's delay.
#ifndef RENDVK_ADAPTER_SCENEWALK_H
#define RENDVK_ADAPTER_SCENEWALK_H

#include "../GpuScene/GpuScene.h"

#include <vector>

namespace dice {
namespace hfe {

namespace world { class IObject; }

namespace geom {

class StaticMesh;
class BundledMesh;
class SkinnedMesh;

// Hands one geometry's state to the GPU scene, registering its instance at the first call, with the
// cull of its object. Returns the instance when it is shown this frame, or the null handle when
// retail would not draw it (a switch, a render flag, a base opacity of 0, content not loaded).
// Defined beside each type's draw (Mesh/*Draw.inc).
::rendvk::gpuscene::InstanceId staticMeshSync(StaticMesh* mesh, const ::rendvk::gpuscene::Cull& cull);
::rendvk::gpuscene::InstanceId bundledMeshSync(BundledMesh* mesh, const ::rendvk::gpuscene::Cull& cull);
::rendvk::gpuscene::InstanceId skinnedMeshSync(SkinnedMesh* mesh, const ::rendvk::gpuscene::Cull& cull);

// Notes the object manager's distance-cull constants for the next walk; called from the adapter's
// visibility update (+0x14). The renderer swaps its own constants (the geometry quality's) into the
// object manager only around that update and the draw (+0x10), and restores the object manager's
// before the deferred pass, so the walk reads them here, as the engine's walk used them.
void sceneWalkNoteCullConstants();

// The walk, at the end of the adapter's deferred pass: `visited` holds the objects the engine's walk
// handed objectDrawerDrawObject this frame (both of the adapter's sets).
void sceneWalk(const std::vector<world::IObject*>& visible, const std::vector<world::IObject*>& drawn);

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // RENDVK_ADAPTER_SCENEWALK_H
