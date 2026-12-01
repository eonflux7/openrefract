// rend-rewrite M5.8: the decals' adapter (Decals.h). Built into the renderer image, where the decal
// and object types live. Retail layer (README, Rules).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Game/Objects/IObject.h"
#include "../../BF2/Game/Objects/ObjectLayoutAccess.h"
#include "../../BF2/Geom/BundledMesh.h"
#include "../../BF2/Geom/DecalSystem/DecalManager.h"
#include "../../BF2/Geom/DecalSystem/DecalObject.h"
#include "../../BF2/Geom/IGeometryTemplate.h"
#include "../../BF2/Geom/SkinnedMesh.h"
#include "../../BF2/Geom/StaticMesh.h"
#include "../../BF2/Math/Mat4.h"

#include "Decals.h"

#include "../Decal/Decal.h"
#include "../GpuScene/GpuScene.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

namespace dice {
namespace hfe {

extern IBase* g_DecalManager;

namespace geom {

namespace {

namespace gs = ::rendvk::gpuscene;

constexpr unsigned int kStaticClass = 0x870CA653u;
constexpr unsigned int kSkinnedClass = 0x870CA652u;
constexpr unsigned int kBundledClass = 0x870CA651u;

// The angles of the surface's normal from the hit's at which a decal fades and is gone: retail
// clipped its quad to faces within the manager's projection angle, 60 degrees (DecalManager
// +0x2C4). [CHOSEN] the fade's start, 15 degrees before it.
constexpr float kFadeAngleEnd = 60.0f;
constexpr float kFadeAngleStart = 45.0f;
// The box's half depth along the normal: the quad's half size for small decals, less for large ones
// so an explosion mark does not reach the roofs around it. [CHOSEN] by eye.
float halfDepth(float size)
{
    return std::min(size, 1.0f + 0.35f * size);
}
// The decal's surface where it covers: [CHOSEN] rough and not metallic (holes, scorches, paint).
constexpr float kRoughness = 0.85f;
constexpr float kMetalness = 0.0f;

// [TEMP] BF2_REND_VK_DECAL_DEBUG: 1 draws every decal ten times its size in magenta, to see where
// decals land; 1 and 2 log each add and each refused one. [RETIRE-WHEN: m5-close] M5.14 drops it.
int debugLevel()
{
    static const int level = [] {
        const char* env = std::getenv("BF2_REND_VK_DECAL_DEBUG");
        return env ? std::atoi(env) : 0;
    }();
    return level;
}

bool debugOn()
{
    return debugLevel() > 0;
}

// Where an owner's decals are placed: the instance of the first geometry up its parent chain, as
// retail's renderer found it (DecalObject +0x20), and for an owner that draws as a part of that
// geometry (a vehicle's turret) the joint of its part.
struct Placement
{
    gs::InstanceId instance;
    uint32_t joint = ::rendvk::decal::kNoJoint;
};

struct Live
{
    ::rendvk::decal::DecalId id;
    DecalObject* object = nullptr;
};

struct State
{
    std::unordered_map<DecalRecord*, Live> records;
    // The objects holding decals: how many, and where their owner's decals are placed (kept from the
    // add, since an owner is destroyed before its decal object leaves the manager's queue).
    struct Held
    {
        uint32_t count = 0;
        bool owned = false;
        Placement placement;
    };
    std::unordered_map<DecalObject*, Held> objects;
    bool loggedNoTexture = false;
};

State& state()
{
    static State s;
    return s;
}

IDecalManager* manager()
{
    return static_cast<IDecalManager*>(g_DecalManager);
}

// The GPU scene instance of a geometry (its type's m_scene), or the null handle.
gs::InstanceId instanceOf(void* geometry)
{
    typedef void* (__thiscall* GetTemplateFn)(void*);
    void** const vtbl = *reinterpret_cast<void***>(geometry);
    IGeometryTemplate* const t =
        static_cast<IGeometryTemplate*>(reinterpret_cast<GetTemplateFn>(vtbl[0x38 / 4])(geometry));
    const unsigned int id = t ? t->getClassId() : 0u;
    if (id == kStaticClass)
        return static_cast<StaticMesh*>(geometry)->m_scene.id;
    if (id == kBundledClass)
        return static_cast<BundledMesh*>(geometry)->m_scene.id;
    if (id == kSkinnedClass)
        return static_cast<SkinnedMesh*>(geometry)->m_scene.id;
    return gs::InstanceId();
}

Placement placementOf(world::IObject* owner)
{
    Placement p;
    world::IObject* object = owner;
    while (object && !world::object_detail::LayoutAccess::geometry(object))
        object = world::object_detail::LayoutAccess::parent(object);
    if (!object)
        return p;
    p.instance = instanceOf(world::object_detail::LayoutAccess::geometry(object));
    if (object != owner)
    {
        const int part = owner->getGeometryPart();
        if (part > 0)
            p.joint = static_cast<uint32_t>(part);
    }
    return p;
}

// Row vectors: out = a * b.
void multiply(const float* a, const float* b, float* out)
{
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            out[r * 4 + c] = a[r * 4 + 0] * b[0 * 4 + c] + a[r * 4 + 1] * b[1 * 4 + c] + a[r * 4 + 2] * b[2 * 4 + c] +
                             a[r * 4 + 3] * b[3 * 4 + c];
}

float linear(unsigned int channel)
{
    return std::pow(float(channel & 0xFFu) / 255.0f, 2.2f);
}

void track(DecalObject* object, int delta, bool owned = false, const Placement& placement = Placement())
{
    State& s = state();
    if (delta > 0)
    {
        State::Held& held = s.objects[object];
        ++held.count;
        held.owned = owned;
        held.placement = placement;
        return;
    }
    const auto found = s.objects.find(object);
    if (found != s.objects.end() && --found->second.count == 0)
        s.objects.erase(found);
}

} // namespace

bool decalAdapterAdd(DecalObject* object, DecalRecord* record, world::IObject* owner, const Mat4& transform,
                     const DecalShape& shape, bool isStatic)
{
    namespace dc = ::rendvk::decal;
    State& s = state();
    const ::rendvk::gfx::Texture texture = ::rendvk::texture::of(shape.texture);
    if (!texture)
    {
        if (!s.loggedNoTexture)
        {
            s.loggedNoTexture = true;
            std::fprintf(stderr, "[rend-vk] decals: a decal template without a loaded texture is not drawn\n");
            std::fflush(stderr);
        }
        return false;
    }
    Placement placement;
    if (owner)
    {
        placement = placementOf(owner);
        if (!placement.instance)
            return false;
    }

    // The box in the world: the quad's axes turned about the normal (setupQuad: corner x' = c x - s z,
    // z' = s x + c z), scaled by its half size, the normal scaled by the half depth.
    const bool debug = debugLevel() == 1;
    if (debugOn())
    {
        int chain = 0;
        world::IObject* o = owner;
        while (o && !world::object_detail::LayoutAccess::geometry(o))
            o = world::object_detail::LayoutAccess::parent(o);
        typedef void* (__thiscall* NextFn)(void*);
        for (void* g = o ? world::object_detail::LayoutAccess::geometry(o) : nullptr; g;
             g = reinterpret_cast<NextFn>((*reinterpret_cast<void***>(g))[0xCC / 4])(g))
            ++chain;
        std::fprintf(stderr, "[rend-vk] decals debug: add owner %p instance %u geometries %d joint %d at %.1f %.1f %.1f\n",
                     static_cast<void*>(owner), placement.instance.index, chain, int(placement.joint), transform.m[12],
                     transform.m[13], transform.m[14]);
    }
    const float* const m = transform.m;
    const float size = shape.size * (debug ? 10.0f : 1.0f);
    const float depth = halfDepth(size);
    float box[16];
    for (int j = 0; j < 3; ++j)
    {
        box[0 * 4 + j] = size * (shape.cosine * m[0 + j] + shape.sine * m[8 + j]);
        box[1 * 4 + j] = depth * m[4 + j];
        box[2 * 4 + j] = size * (-shape.sine * m[0 + j] + shape.cosine * m[8 + j]);
        box[3 * 4 + j] = m[12 + j];
    }
    box[3] = box[7] = box[11] = 0.0f;
    box[15] = 1.0f;
    // An attached decal in its owner's space: the owner's absolute transform is what places its
    // instance (or its part's joint).
    float place[16];
    if (owner)
        multiply(box, owner->getInvAbsoluteTransformation().m, place);
    else
        std::copy(box, box + 16, place);

    IDecalManager* const mgr = manager();
    dc::Desc desc;
    desc.owner = placement.instance;
    desc.joint = placement.joint;
    desc.place = place;
    desc.colour = texture;
    // Texture coordinates: u along the quad's x from the origin, v against its z (s_quadTemplate).
    desc.uv[0] = shape.uvOrigin[0];
    desc.uv[1] = shape.uvOrigin[1] + shape.uvExtent[1];
    desc.uv[2] = shape.uvExtent[0];
    desc.uv[3] = -shape.uvExtent[1];
    desc.tint[0] = linear(shape.diffuse >> 16);
    desc.tint[1] = linear(shape.diffuse >> 8);
    desc.tint[2] = linear(shape.diffuse);
    if (debug)
    {
        desc.tint[0] = 4.0f;
        desc.tint[1] = 0.0f;
        desc.tint[2] = 4.0f;
    }
    desc.roughness = kRoughness;
    desc.metalness = kMetalness;
    desc.fadeAngleStart = kFadeAngleStart;
    desc.fadeAngleEnd = kFadeAngleEnd;
    if (mgr)
    {
        const float fadeDistance = mgr->getFadeDistance();
        if (fadeDistance > 0.0f)
        {
            desc.fadeDistanceEnd = fadeDistance;
            desc.fadeDistanceStart = fadeDistance * std::min(std::max(mgr->getStartFadePercentageOfFadeDistance(), 0.0f), 1.0f);
        }
        // A ring decal lives its time to live (the object retires it then; the clock only fades it);
        // a static one until it is removed.
        const float ttl = mgr->getTimeToLive();
        if (!isStatic && ttl > 0.0f)
        {
            desc.lifetime = ttl;
            desc.fadeOutAge = ttl * std::min(std::max(mgr->getFadeOutAtPercentageOfTimeToLive(), 0.0f), 1.0f);
        }
    }
    const dc::DecalId id = dc::add(desc);
    if (!id)
        return false;
    // The first world and the first attached decal are logged, for the checks.
    static bool loggedWorld = false, loggedAttached = false;
    bool& logged = owner ? loggedAttached : loggedWorld;
    if (!logged)
    {
        logged = true;
        std::fprintf(stderr, "[rend-vk] decals: first %s decal, half size %.3f m%s\n", owner ? "attached" : "world",
                     size, placement.joint != dc::kNoJoint ? ", on a part's joint" : "");
        std::fflush(stderr);
    }
    s.records[record] = Live{id, object};
    track(object, 1, owner != nullptr, placement);
    return true;
}

void decalAdapterFreed(DecalRecord* record)
{
    State& s = state();
    const auto found = s.records.find(record);
    if (found == s.records.end())
        return;
    ::rendvk::decal::remove(found->second.id);
    track(found->second.object, -1);
    s.records.erase(found);
}

void decalAdapterReset()
{
    State& s = state();
    for (auto& entry : s.records)
        ::rendvk::decal::remove(entry.second.id);
    s.records.clear();
    s.objects.clear();
}

bool decalAdapterOwnerDrawn(world::IObject* owner)
{
    if (!owner)
        return true;
    const Placement p = placementOf(owner);
    const bool drawn = gs::wasVisible(p.instance);
    if (debugOn() && !drawn)
        std::fprintf(stderr, "[rend-vk] decals debug: owner %p instance %u not drawn last frame\n",
                     static_cast<void*>(owner), p.instance.index);
    return drawn;
}

void decalAdapterFrame(float seconds, bool enabled)
{
    State& s = state();
    for (auto& entry : s.objects)
    {
        const State::Held& held = entry.second;
        entry.first->renderFlag() = !held.owned || gs::wasVisible(held.placement.instance);
    }
    ::rendvk::decal::setEnabled(enabled);
    ::rendvk::decal::advance(seconds);
}

// rend-rewrite M5.13: DecalRenderer.cpp is out of the Vulkan build (RendVk.cmake). DecalManager still
// holds its renderer by value, so the class keeps its constructor and destructor here, without the
// effect, the vertex buffer and the parameters retail's acquire: the decals are applied by the
// surfaces they lie on (M5.8). Its draw and batching bodies are not built; DecalManager's two
// callers of them are unreachable and have Vulkan arms.
DecalRenderer::DecalRenderer()
    : m_batches()
    , m_dword10(0)
    , m_byte14(0)
    , m_boundTexture(0)
    , m_boundShadowMap(0)
    , m_viewColumn()
    , m_worldViewProjection()
    , m_fadeDistanceAndInterval()
    , m_enabled(true)
    , m_vertexBuffer(0)
    , m_effect(0)
    , m_vertexCursor(0)
    , m_paramFadeDistanceAndInterval(0)
    , m_paramInstanceTransformations(0)
    , m_paramShadowTransformations(0)
    , m_paramShadowTrapezoidMats(0)
    , m_paramShadowViewPortMaps(0)
    , m_paramAmbientColor(0)
    , m_paramSunColor(0)
    , m_paramSunDirection(0)
    , m_paramWorldViewProjection(0)
    , m_paramTexLayer0(0)
    , m_paramShadowMapTex(0)
    , m_paramFogRange(0)
    , m_paramFogColor(0)
    , m_paramWaterFogColor(0)
    , m_paramWaterFogRange(0)
    , m_paramCameraToWater(0)
    , m_paramWorldSpaceCamPos(0)
{
    for (int i = 0; i < 10; ++i)
    {
        m_instanceTransforms[i] = 0;
        m_shadowTransforms[i] = 0;
        m_shadowTrapezoidMats[i] = 0;
    }
}

DecalRenderer::~DecalRenderer()
{
}

} // namespace geom
} // namespace hfe
} // namespace dice
