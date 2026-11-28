// rend-rewrite M2.8, M2.9, M3.4, M3.5: the frame's light from the engine's light manager and the terrain
// (scene::readLighting). Built into the renderer image, where their types live; Scene.h stays free
// of them. Design: docs/rend-rewrite/ (M2.8, M2.9).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Game/Objects/Visual/LightSource.h"
#include "../../BF2/Geom/XpLightManager.h"
#include "../../BF2/Geom/Terrain.h"

#include "Scene.h"

#include <cstdio>
#include <cstdlib>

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
    // The sun's direction: the sky light's.
    if (::dice::hfe::world::LightSource* const sky = lights->getSkyLight())
        copy(l.light.sunDirection, sky->getDirection());

    // The native light (M3.4), converted from the level's sun colour (Lightmanager.sunColor, the
    // dynamic objects' sun): its colour times kSunLux is the sun's illuminance in lux, and the sky
    // dome's colours, display values of 0 to 1, become luminance at kSkyRatio times the sun's
    // illuminance per unit, so a typical dome lights a horizontal surface with about a quarter of the
    // sun's illuminance. Both are tuned by eye; BF2_REND_VK_SUN_LUX and BF2_REND_VK_SKY_RATIO override
    // them.
    const float kSunLux = retailLux();
    static const float kSkyRatio = [] {
        const char* v = std::getenv("BF2_REND_VK_SKY_RATIO");
        return v ? static_cast<float>(std::atof(v)) : 0.2f;
    }();
    const ::dice::hfe::Vec3 sun = lights->getSunColor();
    l.light.sunIlluminance[0] = sun.x * kSunLux;
    l.light.sunIlluminance[1] = sun.y * kSunLux;
    l.light.sunIlluminance[2] = sun.z * kSunLux;
    const float sunLuminance = 0.2126f * l.light.sunIlluminance[0] + 0.7152f * l.light.sunIlluminance[1] +
                               0.0722f * l.light.sunIlluminance[2];
    l.light.environmentIntensity = sunLuminance * kSkyRatio;
    static bool logged = false;
    if (!logged)
    {
        logged = true;
        std::fprintf(stderr,
                     "[rend-vk] light: sun %.0f, %.0f, %.0f lux, sky %.0f cd/m2 per unit (sun colour times %.0f, "
                     "sky ratio %.2f; logged once)\n",
                     l.light.sunIlluminance[0], l.light.sunIlluminance[1], l.light.sunIlluminance[2],
                     l.light.environmentIntensity, kSunLux, kSkyRatio);
        std::fflush(stderr);
    }
    return l;
}

float retailLux()
{
    static const float lux = [] {
        const char* v = std::getenv("BF2_REND_VK_SUN_LUX");
        return v ? static_cast<float>(std::atof(v)) : 80000.0f;
    }();
    return lux;
}

} // namespace scene
} // namespace rendvk
