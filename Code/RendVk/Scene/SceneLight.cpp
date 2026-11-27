// rend-rewrite M2.8, M2.9: the frame's light from the engine's light manager and the terrain
// (scene::readLighting). Built into the renderer image, where their types live; Scene.h stays free
// of them. Design: docs/rend-rewrite/ (M2.8, M2.9).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Game/Objects/Visual/LightSource.h"
#include "../../BF2/Geom/XpLightManager.h"
#include "../../BF2/Geom/Terrain.h"

#include "Scene.h"

namespace dice {
namespace hfe {
namespace geom {
extern LightManager* g_LightManager;  // ModuleGeom.cpp
} // namespace geom
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace scene {

namespace {

void copy(float out[3], const ::dice::hfe::Vec3& in)
{
    out[0] = in.x;
    out[1] = in.y;
    out[2] = in.z;
}

} // namespace

Lighting readLighting()
{
    Lighting l;
    // The terrain's sun and GI colours, which its shader reads in place of the light manager's
    // (Terrain::applyFrameConstants sets suncolor and gicolor from them every frame).
    if (::dice::hfe::geom::Terrain* const terrain = ::dice::hfe::geom::terrain())
    {
        ::dice::hfe::Vec3 c;
        copy(l.terrainSunColour, *terrain->getSunColorRaw(&c));
        copy(l.terrainGIColour, *terrain->getGIColorRaw(&c));
    }
    ::dice::hfe::geom::LightManager* const lights = ::dice::hfe::geom::g_LightManager;
    if (!lights)
        return l;
    // The sky light's direction, which retail's static-mesh draw turns into object space for each
    // instance (StaticMesh::drawVanilla, step 6), and the colours retail hands the static-mesh,
    // leaf and trunk shaders: the sun record's (static sun, tree sun), the table's static sky and
    // single-point colours, and the tree ambient.
    if (::dice::hfe::world::LightSource* const sky = lights->getSkyLight())
        copy(l.sunDirection, sky->getDirection());
    copy(l.sunColour, lights->getStaticSunColor());
    copy(l.skyColour, lights->getStaticSkyColor());
    copy(l.treeSunColour, lights->getTreeSunColor());
    copy(l.treeAmbientColour, lights->getTreeAmbientColor());
    copy(l.pointColour, lights->getSinglePointColor());
    return l;
}

} // namespace scene
} // namespace rendvk
