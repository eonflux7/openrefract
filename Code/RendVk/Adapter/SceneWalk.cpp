// rend-rewrite M5.2: the scene walk; see SceneWalk.h. Built into the renderer image, where the object
// and geometry types live. Retail layer (README, Rules). Design: docs/rend-rewrite/ (M5.2).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Core/Ids.h"
#include "../../BF2/Game/Objects/IObject.h"
#include "../../BF2/Game/Objects/IObjectTemplate.h"
#include "../../BF2/Game/Objects/ObjectLayoutAccess.h"
#include "../../BF2/Geom/IGeometryTemplate.h"
#include "../../BF2/Geom/ObjectDrawerEngine.h"
#include "../../BF2/Math/Vec3.h"
#include "../../BF2/Scene/Object/ObjectManager.h"

#include "SceneWalk.h"

#include "../D3D9Off/Bridge.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dice {
namespace hfe {

// PluginEntry.cpp - the host ObjectManager singleton.
extern IBase* objectManager;

namespace geom {

namespace {

namespace gs = ::rendvk::gpuscene;

// The template class ids (BF2Render.cpp, setLods).
constexpr unsigned int kStaticClass = 0x870CA653u;
constexpr unsigned int kSkinnedClass = 0x870CA652u;
constexpr unsigned int kBundledClass = 0x870CA651u;

// Retail's distance cull for the objects below one object (ObjectManager::setObjectCullConsts and
// cullAndAddObjectHierarchy): set at each root and again at each soldier or player-controlled
// object, inherited by the objects below. An object whose cull radius is at least the threshold
// uses the main constants, a smaller one the sub constants.
struct CullScope
{
    float mainArea = 0.0f;  // c^2 of the main constants: the PCO constant's for soldiers and vehicles
    float threshold = 0.0f;  // 0.8 times the cull radius of the object that set the scope
};

struct Constants
{
    float cullConst = 4.0f;     // ObjectManager +0x110
    float cullConstPco = 5.0f;  // +0x114
    float minCull = 100.0f;     // +0x118
};

// A sphere around everything a level holds (maps are at most 4 km across).
constexpr float kWorldRadius = 100000.0f;

// The root query's predicate: every object, and the flag that keeps the grid query from adding
// children (ObjectManager::getObjectsFromGridByRadiusInternal).
class RootPredicator : public ObjectDrawerFlagPredicator
{
public:
    RootPredicator() : ObjectDrawerFlagPredicator(0x01000000u) {}
    bool predicate(world::IObject*) override { return true; }
};

struct Walk
{
    uint64_t frame = 0;
    std::vector<world::IObject*> roots;
    std::vector<world::IObject*> rootsNoCollision;
    std::vector<world::IObject*> visited;  // sorted
    std::vector<gs::InstanceId> shownLast;
    std::vector<gs::InstanceId> shownNow;
    std::vector<uint64_t> stamp;  // by instance index: the frame it was last shown in
    Constants constants;
    uint32_t objects = 0;
    uint32_t geometries = 0;
    uint32_t pushes = 0;
};

Walk& walk()
{
    static Walk w;
    return w;
}

bool isControlled(const world::IObject* object)
{
    const unsigned int id = object->getTemplate()->getClassID();
    return id == world::CID_SoldierTemplate || id == world::CID_PlayerControlObjectTemplate;
}

// The object's cull radius: its visual radius times its template's cull-radius scale.
float cullRadius(const world::IObject* object)
{
    return object->getTemplate()->getCullRadiusScale() * object->getVisualBoundingRadius();
}

CullScope scopeOf(const world::IObject* object, const Constants& k)
{
    CullScope scope;
    const float c = isControlled(object) ? k.cullConstPco : k.cullConst;
    scope.mainArea = c * c;
    scope.threshold = 0.8f * cullRadius(object);
    return scope;
}

// Retail's cull of one object's geometry in the scene's terms (gpuscene::Cull): drawn while
// |p - camera|^2 - r^2 <= max(pi r^2 C zoom 10, zoom M^2 m), fading over a fifth of that on either
// side, with C and m the main constants' (c^2 and 1) or the sub constants' (half the ordinary c^2 and
// a quarter). So the cull size is 1 / sqrt(10 pi C) and the keep distance M sqrt(m).
gs::Cull cullOf(const world::IObject* object, const CullScope& scope, const Constants& k)
{
    const float radius = cullRadius(object);
    const bool main = !(scope.threshold > radius);
    const float area = main ? scope.mainArea : 0.5f * k.cullConst * k.cullConst;
    gs::Cull cull;
    cull.radius = radius;
    cull.size = area > 0.0f ? 1.0f / std::sqrt(10.0f * 3.1415927f * area) : 0.0f;
    cull.keepDistance = main ? k.minCull : 0.5f * k.minCull;
    cull.fadeBand = 0.2f;
    return cull;
}

void shown(Walk& w, gs::InstanceId id)
{
    if (!id)
        return;
    if (w.stamp.size() <= id.index)
        w.stamp.resize(size_t(id.index) + 1, 0);
    if (w.stamp[id.index] == w.frame)
        return;
    w.stamp[id.index] = w.frame;
    w.shownNow.push_back(id);
}

// One geometry of an object's chain: its type's sync, or nothing for a geometry that is not a mesh
// (the compiled roads, logged by the adapter's deferred pass).
void sync(Walk& w, void* geometry, const gs::Cull& cull)
{
    typedef void* (__thiscall* GetTemplateFn)(void*);
    void** const vtbl = *reinterpret_cast<void***>(geometry);
    IGeometryTemplate* const t =
        static_cast<IGeometryTemplate*>(reinterpret_cast<GetTemplateFn>(vtbl[0x38 / 4])(geometry));
    const unsigned int id = t ? t->getClassId() : 0u;
    ++w.geometries;
    if (id == kStaticClass)
        shown(w, staticMeshSync(static_cast<StaticMesh*>(geometry), cull));
    else if (id == kBundledClass)
        shown(w, bundledMeshSync(static_cast<BundledMesh*>(geometry), cull));
    else if (id == kSkinnedClass)
        shown(w, skinnedMeshSync(static_cast<SkinnedMesh*>(geometry), cull));
}

// One object and the objects below it, pruned as the engine's walk prunes them: a disabled or
// invisible object hides its whole tree.
void visit(Walk& w, world::IObject* object, CullScope scope, bool root)
{
    const unsigned int flags = object->getFlags();
    if ((flags & world::IObject::OFIsDisabled) != 0 || (flags & world::IObject::OFIsVisible) == 0)
        return;
    ++w.objects;
    if (root || isControlled(object))
        scope = scopeOf(object, w.constants);

    void* const geometry = world::object_detail::LayoutAccess::geometry(object);
    // The transform push objectDrawerDrawObject makes, without its decal call, for an object the
    // engine's walk did not visit.
    if (!std::binary_search(w.visited.begin(), w.visited.end(), object))
    {
        if (geometry)
        {
            object->updateGeometry();
            ++w.pushes;
        }
        else if (object->getGeometryPart() > 0)
        {
            object->getAbsoluteTransformation();
            object->updateGeometry();
            ++w.pushes;
        }
    }
    if (geometry)
    {
        const gs::Cull cull = cullOf(object, scope, w.constants);
        typedef void* (__thiscall* NextFn)(void*);
        for (void* g = geometry; g; g = reinterpret_cast<NextFn>((*reinterpret_cast<void***>(g))[0xCC / 4])(g))
            sync(w, g, cull);
    }
    for (world::IObject* child = object->getChild(); child; child = child->getSibling())
        visit(w, child, scope, false);
}

} // namespace

void sceneWalk(const std::vector<world::IObject*>& visible, const std::vector<world::IObject*>& drawn)
{
    const ::rendvk::scene::CpuTimer timer("scene walk");
    Walk& w = walk();
    ++w.frame;
    w.objects = w.geometries = w.pushes = 0;
    w.visited.assign(visible.begin(), visible.end());
    w.visited.insert(w.visited.end(), drawn.begin(), drawn.end());
    std::sort(w.visited.begin(), w.visited.end());

    world::ObjectManager* const manager = static_cast<world::ObjectManager*>(static_cast<void*>(objectManager));
    if (manager)
    {
        w.constants.cullConst = manager->getDistanceCullConst();
        w.constants.cullConstPco = manager->getDistanceCullConstPCO();
        w.constants.minCull = manager->getMinCullDistance();
        // Every root object in the grids: a sphere over the whole world in the collision and the
        // no-collision grids. The predicate takes every object, and its 0x01000000 flag keeps the
        // query from adding children, which the walk reaches itself. (getAllObjectsFromGrid
        // rebuilds a map of every registered object on each call, which measured 4.7 ms a frame.)
        static RootPredicator predicator;
        const Vec3 centre = {0.0f, 0.0f, 0.0f};
        w.roots.clear();
        manager->getObjectsFromGrid(centre, kWorldRadius, w.roots, reinterpret_cast<world::ObjectPredicator*>(&predicator));
        w.rootsNoCollision.clear();
        manager->getNoCollisionObjectsFromGrid(centre, kWorldRadius, w.rootsNoCollision,
                                               reinterpret_cast<world::ObjectPredicator*>(&predicator));
        for (world::IObject* root : w.roots)
            if (root && !root->getParent())
                visit(w, root, CullScope(), true);
        for (world::IObject* root : w.rootsNoCollision)
            if (root && !root->getParent())
                visit(w, root, CullScope(), true);
    }

    // What no sync showed this frame is hidden: under a hidden object, out of the grids, or refused
    // by its type's switches.
    for (const gs::InstanceId id : w.shownLast)
        if (id.index >= w.stamp.size() || w.stamp[id.index] != w.frame)
            gs::setHidden(id, true);
    w.shownLast.swap(w.shownNow);
    w.shownNow.clear();

    if (::rendvk::gfx::Device* const device = ::rendvk::bridge::device())
    {
        device->addCount("scene walk objects", w.objects);
        device->addCount("scene walk geometries", w.geometries);
        device->addCount("scene walk shown", static_cast<uint64_t>(w.shownLast.size()));
        device->addCount("scene walk pushes", w.pushes);
    }
}

} // namespace geom
} // namespace hfe
} // namespace dice
