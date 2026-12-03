// rend-rewrite M2.8, M2.9, M3.4, M3.5, M3.10: the frame's light from the engine's light manager
// (scene::readLighting). Built into the renderer image, where their types live; Scene.h stays free
// of them. Design: docs/subsystems/renderer/ (M2.8, M2.9).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Game/Objects/Visual/LightSource.h"
#include "../../BF2/Geom/XpLightManager.h"

#include "Scene.h"

#include "../Light/Light.h"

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
    ::dice::hfe::geom::LightManager* const lights = ::dice::hfe::geom::g_LightManager;
    if (!lights)
        return l;
    // The sun's direction: the sky light's.
    if (::dice::hfe::world::LightSource* const sky = lights->getSkyLight())
        copy(l.light.sunDirection, sky->getDirection());

    // The native light (M3.4), converted from the level's sun colour (Lightmanager.sunColor, the
    // dynamic objects' sun): its colour times retailLux() is the sun's illuminance in lux.
    //
    // The sky dome lights what the sun does not. Its intensity (cd/m2 per unit of the captured dome)
    // keeps the level's own balance between the two (M6.10): a white floor lit by the sky alone is
    // kSkyBalance times the level's sky colour over its sun colour (Lightmanager.skyColor and
    // sunColor, by luminance) as bright as the same floor facing the sun. The dome's textures are
    // painted, not measured, so how bright it is says little about the light: Daqing's overcast dome
    // is a quarter as bright as Karkand's while its sky colour is about half its sun, as on Dalian.
    // Until the capture's brightness is read back (light::skyUp, a few frames after it), the dome is
    // kSkyRatio times the sun's luminance per unit, the M3.4 conversion. The display colours (the
    // fog, the flare) keep that conversion, so they look as tuned whatever the dome. kSkyBalance
    // keeps Dalian, FuShe, Karkand and Dragon Valley's sky light where M6.10 tuned it, on average:
    // the geometric mean of their changes is 1. BF2_REND_VK_SKY_BALANCE and BF2_REND_VK_SKY_RATIO
    // override them.
    const float kSunLux = retailLux();
    static const float kSkyRatio = [] {
        const char* v = std::getenv("BF2_REND_VK_SKY_RATIO");
        return v ? static_cast<float>(std::atof(v)) : 0.2f;
    }();
    static const float kSkyBalance = [] {
        const char* v = std::getenv("BF2_REND_VK_SKY_BALANCE");
        return v ? static_cast<float>(std::atof(v)) : 0.62f;
    }();
    const ::dice::hfe::Vec3 sun = lights->getSunColor();
    l.light.sunIlluminance[0] = sun.x * kSunLux;
    l.light.sunIlluminance[1] = sun.y * kSunLux;
    l.light.sunIlluminance[2] = sun.z * kSunLux;
    const float sunLuminance = 0.2126f * l.light.sunIlluminance[0] + 0.7152f * l.light.sunIlluminance[1] +
                               0.0722f * l.light.sunIlluminance[2];
    const ::dice::hfe::Vec3& skyColour = lights->getSkyColor();
    const float retailSun = 0.2126f * sun.x + 0.7152f * sun.y + 0.0722f * sun.z;
    const float retailSky = 0.2126f * skyColour.x + 0.7152f * skyColour.y + 0.0722f * skyColour.z;
    const float skyUp = ::rendvk::light::skyUp();
    const bool balanced = skyUp > 0.0f && retailSun > 0.0f;
    const float balance = balanced ? kSkyBalance * retailSky / retailSun : 0.0f;
    l.light.displayIntensity = sunLuminance * kSkyRatio;
    l.light.environmentIntensity =
        balanced ? balance * sunLuminance / (3.14159265f * skyUp) : l.light.displayIntensity;
    static float loggedSkyUp = -1.0f;
    if (skyUp != loggedSkyUp)
    {
        loggedSkyUp = skyUp;
        std::fprintf(stderr,
                     "[rend-vk] light: sun %.0f, %.0f, %.0f lux, sky %.0f cd/m2 per unit (%s; sun colour times %.0f, "
                     "sky colour over sun %.3f, balance %.2f, dome %.4f up)\n",
                     l.light.sunIlluminance[0], l.light.sunIlluminance[1], l.light.sunIlluminance[2],
                     l.light.environmentIntensity, balanced ? "balanced" : "until the capture is read", kSunLux,
                     retailSun > 0.0f ? retailSky / retailSun : 0.0f, kSkyBalance, skyUp);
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
