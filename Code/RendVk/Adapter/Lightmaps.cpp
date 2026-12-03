// rend-rewrite M6.17: lightmap generation out of the Vulkan build. Retail layer (README, Rules;
// decision 9).
//
// The Vulkan flavour replaces Geom/LightmapGeneration/ and Geom/StaticMeshLightmapGeneration.cpp
// with this unit: generating lightmaps is the editor's work, and the game only reads them. What
// the engine still names from those units is answered here:
//
// - the device teardown destroys the generation singleton, which this build never makes;
// - a static mesh's silhouette draw, which only lightmap generation and the D3D9 shadow pass call,
//   stops. (Its light-sampler slots stop in StaticMesh.cpp.)
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/StaticMesh.h"

#include <cstdio>
#include <cstdlib>

namespace dice {
namespace hfe {
namespace geom {

void destroyLightmapGenerationSingleton() {}

void StaticMesh::drawSilhouette(void*, int)
{
    std::fprintf(stderr, "[FRONTIER] dice::hfe::geom::StaticMesh::drawSilhouette reached: the Vulkan "
                         "build draws no D3D9 silhouette\n");
    std::fflush(stderr);
    std::abort();
}

} // namespace geom
} // namespace hfe
} // namespace dice
