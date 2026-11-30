// rend-rewrite M5.2: where the GPU scene's changes come from. Retail layer (README, Rules). Design:
// docs/rend-rewrite/ (M5.2).
//
// The scene draws every registered instance until it is hidden or removed (GpuScene/GpuScene.h), so
// the retail layer hands it each geometry's state whether the camera sees it or not. The engine's
// walk visits only what is in the camera's frustum and past its distance cull, so it is not the
// source: at the end of the adapter's deferred pass, sceneWalk walks every object the object manager
// holds in its grids, down their trees, and hands each geometry over through its type's sync. An
// object is drawn only while it and every object above it are enabled and visible, as the engine's
// walk prunes its trees; an instance that no sync showed this frame is hidden. Objects the engine's
// walk did not visit get the transform push it would have made (without the decal call), so their
// geometries see their current matrices. Each object's cull is retail's distance cull converted
// into the scene's terms (gpuscene::Cull).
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

// The walk, at the end of the adapter's deferred pass: `visited` holds the objects the engine's walk
// handed objectDrawerDrawObject this frame (both of the adapter's sets).
void sceneWalk(const std::vector<world::IObject*>& visible, const std::vector<world::IObject*>& drawn);

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // RENDVK_ADAPTER_SCENEWALK_H
