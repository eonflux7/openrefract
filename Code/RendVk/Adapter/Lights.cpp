// rend-rewrite M6.7: the engine's light sources as native lights; see Lights.h. Built into the
// renderer image, where the light and geometry types live. Retail layer (README, Rules). Design:
// docs/subsystems/renderer/ (M6.7).
//
// Every frame each point and spot light the light manager owns is converted:
// - the position and the spot's axis from the light's absolute transformation; the range is retail's
//   outer attenuation (getAttenuationRange2, which the engine shrinks as an effect fades), times the
//   light manager's dynamicLightRangeScale for a light that is not a placed lamp, as
//   xpLightFillRecord applies it;
// - the colour keeps retail's chromaticity; the intensity in candela matches retail's illuminance at
//   half the range relative to the sun's conversion (scene::retailLux): retail lights with
//   colour * (1 - d^2 / range^2) per unit of the sun's colour (RaShaderBM.fx, the point light's
//   attenuation), 0.75 of the colour at half the range, which the native falloff (inverse square,
//   windowed by (1 - (d / range)^4)^2) reaches with the intensity below;
// - the kind, from the template: a placed lamp (castsStaticShadow: the lightmaps' red channel holds
//   its light) is a baked fallback with a cached shadow, its fixture (the meshes of the objects above
//   it) left out of its faces; a muzzle flash (the em_muzz templates) has a
//   live shadow, sits just ahead of its muzzle and leaves its carriers (the objects above it, their
//   meshes) out of its faces, first of all when the viewer holds it (a carrier drawn in the overlay);
//   a burning wreck (em_dstate) and an explosion keep cached faces; the rest (backblast, a missile's
//   ignition) are drawn live like a flash;
// - the source's radius per kind: a few centimetres for a flash, a lamp's bulb, the fireball for an
//   explosion (a fifth of its range).
// A dynamic light the engine disabled is left out; the placed lamps are kept, since the light manager
// registers them disabled and still considers them (updateXpLight).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Game/Objects/IObject.h"
#include "../../BF2/Game/Objects/IObjectTemplate.h"
#include "../../BF2/Game/Objects/ObjectLayoutAccess.h"
#include "../../BF2/Game/Objects/Visual/LightSource.h"
#include "../../BF2/Game/Objects/Visual/LightSourceTemplate.h"
#include "../../BF2/Geom/BundledMesh.h"
#include "../../BF2/Geom/IGeometryTemplate.h"
#include "../../BF2/Geom/SkinnedMesh.h"
#include "../../BF2/Geom/StaticMesh.h"
#include "../../BF2/Geom/XpLightManager.h"

#include "Lights.h"

#include "../Lights/Lights.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace dice {
namespace hfe {
namespace geom {
extern LightManager* g_LightManager;  // ModuleGeom.cpp
} // namespace geom
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

namespace {

namespace geom = ::dice::hfe::geom;
namespace world = ::dice::hfe::world;
namespace gs = ::rendvk::gpuscene;

// The template class ids (BF2Render.cpp, setLods).
constexpr unsigned int kStaticClass = 0x870CA653u;
constexpr unsigned int kSkinnedClass = 0x870CA652u;
constexpr unsigned int kBundledClass = 0x870CA651u;

// Retail's attenuation at half the range (1 - 1/4) over the native window there ((1 - 1/16)^2).
constexpr float kHalfRangeRatio = 0.75f / 0.87890625f;
// How far ahead of its muzzle a flash sits, metres, along its transformation's z axis. [CHOSEN]
constexpr float kFlashAhead = 0.1f;
// The sources' radii, metres. [CHOSEN]
constexpr float kFlashRadius = 0.03f;
constexpr float kLampRadius = 0.08f;
constexpr float kEffectRadius = 0.2f;
constexpr float kFireRadius = 1.0f;
constexpr float kExplosionShare = 0.2f;  // of the range
// How many objects above a flash give their meshes to leave out.
constexpr int kCarrierDepth = 4;
// Live slots' priorities (Lights.h, Desc::priority).
constexpr uint8_t kOwnFlash = 0;
constexpr uint8_t kExplosion = 1;
constexpr uint8_t kFlash = 2;
constexpr uint8_t kLamp = 3;

bool contains(const std::string& name, const char* part)
{
    std::string lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return lower.find(part) != std::string::npos;
}

// The scene instance of one geometry of an object's chain, or the null handle.
gs::InstanceId instanceOf(void* geometry)
{
    typedef void* (__thiscall* GetTemplateFn)(void*);
    void** const vtbl = *reinterpret_cast<void***>(geometry);
    geom::IGeometryTemplate* const t =
        static_cast<geom::IGeometryTemplate*>(reinterpret_cast<GetTemplateFn>(vtbl[0x38 / 4])(geometry));
    const unsigned int id = t ? t->getClassId() : 0u;
    if (id == kStaticClass)
        return static_cast<geom::StaticMesh*>(geometry)->m_scene.id;
    if (id == kBundledClass)
        return static_cast<geom::BundledMesh*>(geometry)->m_scene.id;
    if (id == kSkinnedClass)
        return static_cast<geom::SkinnedMesh*>(geometry)->m_scene.id;
    return gs::InstanceId();
}

// The meshes of the objects above `light`, nearest first, up to the desc's room; whether one of them
// is drawn in the overlay (the viewer holds it).
bool carriers(world::IObject* light, lights::Desc& d)
{
    typedef void* (__thiscall* NextFn)(void*);
    uint32_t count = 0;
    bool held = false;
    world::IObject* object = light->getParent();
    for (int depth = 0; object && depth < kCarrierDepth; ++depth, object = object->getParent())
        for (void* geometry = world::object_detail::LayoutAccess::geometry(object); geometry;
             geometry = reinterpret_cast<NextFn>((*reinterpret_cast<void***>(geometry))[0xCC / 4])(geometry))
        {
            const gs::InstanceId id = instanceOf(geometry);
            gs::Layer layer;
            if (!gs::layer(id, layer))
                continue;
            held = held || layer != gs::Layer::world;
            if (count < gs::kLocalExcluded)
                d.excluded[count++] = id;
        }
    return held;
}

// The calibration check: the first light of each kind is measured once (lights::measure) at half its
// range against retail's luminance there for a white Lambert surface facing it, colour * lux * 0.75 / pi
// (the green channel).
void calibrate(const lights::Desc& d, float green, float lux, const char* kind, const std::string& name)
{
    static std::vector<std::string> done;
    if (std::find(done.begin(), done.end(), kind) != done.end())
        return;
    done.push_back(kind);
    const std::string label = std::string(kind) + " " + name;
    lights::measure(d, 0.5f * d.range, label.c_str(), green * lux * 0.75f / 3.14159265f);
}

} // namespace

void lightsUpdate()
{
    std::vector<lights::Desc> out;
    geom::LightManager* const manager = geom::g_LightManager;
    if (!manager)
    {
        lights::submit(nullptr, 0);
        return;
    }
    std::vector<world::LightSource*> owned;
    manager->getLightsByMask(owned, 0u, 0u);
    const float lux = scene::retailLux();
    const float dynamicScale = manager->getDynamicLightRangeScale();
    out.reserve(owned.size());
    for (world::LightSource* source : owned)
    {
        const world::LightSourceTemplate* const t =
            static_cast<const world::LightSourceTemplate*>(source->getTemplate());
        if (!t)
            continue;
        const int type = t->getLightTypeEnum();
        if (type != 1 && type != 2)
            continue;
        const bool lamp = t->getCastsStaticShadow();
        if (!lamp && !source->getEnabled())
            continue;
        const float range = source->getAttenuationRange2() * (lamp ? 1.0f : dynamicScale);
        const ::dice::hfe::Vec3& colour = source->getColor();
        if (range <= 0.0f || (colour.x <= 0.0f && colour.y <= 0.0f && colour.z <= 0.0f))
            continue;
        const float* const m = source->getAbsoluteTransformation().m;

        lights::Desc d;
        d.key = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(source));
        d.position[0] = m[12];
        d.position[1] = m[13];
        d.position[2] = m[14];
        d.range = range;
        const float half = 0.5f * range;
        const float scale = kHalfRangeRatio * lux * half * half;
        d.intensity[0] = colour.x * scale;
        d.intensity[1] = colour.y * scale;
        d.intensity[2] = colour.z * scale;
        if (type == 2)
        {
            const ::dice::hfe::Vec3& axis = source->getAbsoluteDirection();
            d.spot = true;
            d.direction[0] = axis.x;
            d.direction[1] = axis.y;
            d.direction[2] = axis.z;
            // [CHOSEN] the cone angles as full angles in degrees, the wider one where the light ends.
            const float a = source->getConeAngle1(), b = source->getConeAngle2();
            const float degrees = 3.14159265f / 180.0f;
            d.outerAngle = 0.5f * std::max(a, b) * degrees;
            d.innerAngle = 0.5f * std::min(a, b) * degrees;
        }
        const std::string& name = t->getName();
        if (lamp)
        {
            d.bakedFallback = true;
            d.shadow = lights::Shadow::cached;
            d.priority = kLamp;
            d.sourceRadius = kLampRadius;
            // Its fixture (the bundle that carries it) encloses it: left out of its faces.
            carriers(source, d);
        }
        else if (contains(name, "muzz"))
        {
            d.shadow = lights::Shadow::live;
            d.sourceRadius = kFlashRadius;
            d.priority = carriers(source, d) ? kOwnFlash : kFlash;
            const float length = std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10]);
            if (length > 1e-4f)
                for (int i = 0; i < 3; ++i)
                    d.position[i] += m[8 + i] / length * kFlashAhead;
        }
        else if (contains(name, "dstate"))
        {
            d.shadow = lights::Shadow::cached;
            d.priority = kExplosion;
            d.sourceRadius = kFireRadius;
        }
        else if (contains(name, "exp"))
        {
            d.shadow = lights::Shadow::cached;
            d.priority = kExplosion;
            d.sourceRadius = std::min(std::max(range * kExplosionShare, 0.3f), 3.0f);
        }
        else
        {
            d.shadow = lights::Shadow::live;
            d.priority = kFlash;
            d.sourceRadius = kEffectRadius;
            carriers(source, d);
        }
        calibrate(d, colour.y, lux, lamp ? "lamp" : contains(name, "muzz") ? "muzzle flash"
                                              : contains(name, "exp") ? "explosion" : "effect", name);
        out.push_back(d);
    }
    lights::submit(out.data(), static_cast<uint32_t>(out.size()));
}

} // namespace retail
} // namespace rendvk
