// rend-rewrite M3.6: the per-type counts of the ObjectDrawer's walk, for the GPU scene's design.
// Retail layer (README, Rules). Design: docs/rend-rewrite/ (M3.6).
#ifndef RENDVK_MESH_OBJECT_CENSUS_H
#define RENDVK_MESH_OBJECT_CENSUS_H

namespace dice {
namespace hfe {
namespace geom {

// Counts what the ObjectDrawer `drawer` walked this frame, after its deferred pass: the objects of
// its two sets that the pass draws, their geometries by type (static, bundled, skinned, other), the
// bundled meshes' part matrices and the skinned meshes' bones, and how many of those changed since
// the geometry was last walked. The counts go to the timing file as "census <name>"
// (Device::addCount). Does nothing while timing is off.
void objectDrawerCount(void* drawer);

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // RENDVK_MESH_OBJECT_CENSUS_H
