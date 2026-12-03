// rend-rewrite M3.6, M3.7: the per-type counts of the engine adapter's walk (Adapter/Drawer.cpp).
// Retail layer (README, Rules). Design: docs/subsystems/renderer/ (M3.6, M3.7).
#ifndef RENDVK_ADAPTER_CENSUS_H
#define RENDVK_ADAPTER_CENSUS_H

#include "../../BF2/Geom/ObjectDrawerEngine.h"

namespace dice {
namespace hfe {
namespace geom {

// Counts what the adapter's deferred pass walked this frame over its two sets, `visible` and
// `drawn`: the objects it hands over, their geometries by type (static, bundled, skinned, other), the
// bundled meshes' part matrices and the skinned meshes' bones, and how many of those changed since
// the geometry was last walked. The counts go to the timing file as "census <name>"
// (Device::addCount). Does nothing while timing is off.
void objectDrawerCount(const ObjectDrawerSet& visible, const ObjectDrawerSet& drawn);

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // RENDVK_ADAPTER_CENSUS_H
