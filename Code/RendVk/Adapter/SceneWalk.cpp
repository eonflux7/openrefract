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
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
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
    bool controlled = false;  // set by a soldier or a player-controlled object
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

// The share of the other roots the safety net re-checks each frame: every root within this many
// frames.
constexpr uint32_t kSweepFrames = 32;

// The frames a difference may last in the check mode: the sweep's period, and the frame it began in.
constexpr uint64_t kCheckTolerance = kSweepFrames + 1;

// One instance's last showing: the frame, the root whose sync showed it and its generation (an
// instance index is reused once removed).
struct Slot
{
    uint64_t frame = 0;
    world::IObject* owner = nullptr;
    uint32_t generation = 0;
};

// A root the walk has synced: its object id (to tell a new object at a freed address) and the
// instances its last sync showed, some of which a later sync of another root may have taken over.
struct RootRecord
{
    unsigned int id = 0;
    std::vector<gs::InstanceId> shown;
};

// A root to sync again the next frame, by pointer and object id: the registry tells whether it is
// still the same object.
struct Again
{
    unsigned int id = 0;
    world::IObject* object = nullptr;
};

// A difference the check mode found, by object: since when it lasts, and whether it was logged.
struct CheckMiss
{
    uint64_t first = 0;
    uint64_t last = 0;
    bool logged = false;
};

struct Walk
{
    uint64_t frame = 0;
    std::vector<world::IObject*> roots;      // the grid query's
    std::vector<world::IObject*> rootsNoCollision;
    std::vector<world::IObject*> visited;    // sorted
    std::vector<world::IObject*> due;        // this frame's roots to sync
    std::vector<gs::InstanceId> scratch;     // what the root being synced shows
    std::vector<gs::InstanceId> leftovers;   // shown before by a synced root, not this time
    std::vector<Slot> slots;                 // by instance index
    std::unordered_map<world::IObject*, RootRecord> records;
    std::vector<Again> again;                // synced next frame: dynamic, or changed by their sync
    std::vector<Again> againNext;
    std::vector<world::IObject*> dynamic;    // this frame's dynamic roots, sorted
    // The sweep: the object ids of the roots at the last refresh, by id modulo kSweepFrames, so
    // that a root keeps its frame in every pass.
    std::vector<unsigned int> sweep[kSweepFrames];
    bool swept = false;                      // a refresh has run
    world::IObject* root = nullptr;          // the root being synced
    Constants constants;
    bool constantsKnown = false;
    Constants noted;           // the last sceneWalkNoteCullConstants's
    bool notedValid = false;
    uint32_t objects = 0;
    uint32_t geometries = 0;
    uint32_t pushes = 0;
    uint32_t shownCount = 0;

    // The check mode (BF2_REND_VK_WALK_CHECK=1).
    bool checking = false;
    world::IObject* checkObject = nullptr;   // the object whose sync runs
    std::vector<gs::InstanceId> checkShown;  // sorted by index after the check walk
    std::unordered_map<world::IObject*, CheckMiss> misses;
    std::unordered_map<world::IObject*, std::string> missWhat;
    uint64_t checkDiffers = 0;
    uint64_t longestMiss = 0;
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
    scope.controlled = isControlled(object);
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

// The scene's own cull (M6.11) for what does not move: drawn while its cull radius covers the
// scene's minimum of pixels on screen (gpuscene::Cull::byPixels), up to the view's range. The
// template's cull-radius scale still widens it, as the content's authors meant. Soldiers, vehicles
// and everything below them, and every skinned mesh, keep retail's cull: the engine updates them
// only while its own walk, culling with retail's constants, visits them, so drawn further they
// would stand still (README, the scene walk).
gs::Cull staticCullOf(const world::IObject* object)
{
    gs::Cull cull;
    cull.radius = cullRadius(object);
    cull.fadeBand = 0.2f;
    cull.byPixels = true;
    return cull;
}

void shown(Walk& w, gs::InstanceId id)
{
    if (!id)
        return;
    if (w.checking)
    {
        w.checkShown.push_back(id);
        return;
    }
    if (w.slots.size() <= id.index)
        w.slots.resize(size_t(id.index) + 1);
    Slot& slot = w.slots[id.index];
    if (slot.frame == w.frame && slot.generation == id.generation)
        return;
    slot.frame = w.frame;
    slot.owner = w.root;
    slot.generation = id.generation;
    w.scratch.push_back(id);
    ++w.shownCount;
}

// One geometry of an object's chain: its type's sync, or nothing for a geometry that is not a mesh
// (the compiled roads, logged by the adapter's deferred pass). Static and bundled meshes take
// `staticCull`, skinned ones `cull` (staticCullOf).
void sync(Walk& w, void* geometry, const gs::Cull& cull, const gs::Cull& staticCull)
{
    typedef void* (__thiscall* GetTemplateFn)(void*);
    void** const vtbl = *reinterpret_cast<void***>(geometry);
    IGeometryTemplate* const t =
        static_cast<IGeometryTemplate*>(reinterpret_cast<GetTemplateFn>(vtbl[0x38 / 4])(geometry));
    const unsigned int id = t ? t->getClassId() : 0u;
    ++w.geometries;
    if (id == kStaticClass)
        shown(w, staticMeshSync(static_cast<StaticMesh*>(geometry), staticCull));
    else if (id == kBundledClass)
        shown(w, bundledMeshSync(static_cast<BundledMesh*>(geometry), staticCull));
    else if (id == kSkinnedClass)
        shown(w, skinnedMeshSync(static_cast<SkinnedMesh*>(geometry), cull));
}

// One object and the objects below it, pruned as the engine's walk prunes them: a disabled or
// invisible object hides its whole tree.
void visit(Walk& w, world::IObject* object, CullScope scope, bool root)
{
    w.checkObject = object;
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
    // The objects below first: a geometry with parts (a vehicle's) reads their matrices, which their
    // push brings up to date.
    for (world::IObject* child = object->getChild(); child; child = child->getSibling())
        visit(w, child, scope, false);
    if (geometry)
    {
        const gs::Cull cull = cullOf(object, scope, w.constants);
        const gs::Cull staticCull = scope.controlled ? cull : staticCullOf(object);
        typedef void* (__thiscall* NextFn)(void*);
        for (void* g = geometry; g; g = reinterpret_cast<NextFn>((*reinterpret_cast<void***>(g))[0xCC / 4])(g))
        {
            w.checkObject = object;
            sync(w, g, cull, staticCull);
        }
    }
}

world::IObject* rootOf(world::IObject* object)
{
    while (object->getParent())
        object = object->getParent();
    return object;
}

// Whether the object is a root in the object manager's grids, which every drawn tree hangs from.
bool inGrid(world::IObject* object)
{
    return !object->getParent() && object->getGridCullerObject() != nullptr;
}

// The grid query: every root in the collision and the no-collision grids, a sphere over the whole
// world each. The predicate takes every object, and its 0x01000000 flag keeps the query from adding
// children, which the walk reaches itself. (getAllObjectsFromGrid rebuilds a map of every
// registered object on each call, which measured 4.7 ms a frame.)
void queryRoots(Walk& w, world::ObjectManager* manager)
{
    static RootPredicator predicator;
    const Vec3 centre = {0.0f, 0.0f, 0.0f};
    w.roots.clear();
    manager->getObjectsFromGrid(centre, kWorldRadius, w.roots, reinterpret_cast<world::ObjectPredicator*>(&predicator));
    w.rootsNoCollision.clear();
    manager->getNoCollisionObjectsFromGrid(centre, kWorldRadius, w.rootsNoCollision,
                                           reinterpret_cast<world::ObjectPredicator*>(&predicator));
    w.roots.insert(w.roots.end(), w.rootsNoCollision.begin(), w.rootsNoCollision.end());
    w.roots.erase(std::remove_if(w.roots.begin(), w.roots.end(),
                                 [](world::IObject* o) { return !o || o->getParent(); }),
                  w.roots.end());
    std::sort(w.roots.begin(), w.roots.end());
    w.roots.erase(std::unique(w.roots.begin(), w.roots.end()), w.roots.end());
}

// The instances of the record that its root showed last and that no sync has shown since, as
// leftovers to hide once every due root is synced.
void collectLeftovers(Walk& w, world::IObject* root, const RootRecord& record)
{
    for (const gs::InstanceId id : record.shown)
    {
        const Slot& slot = w.slots[id.index];
        if (slot.owner == root && slot.generation == id.generation && slot.frame != w.frame)
            w.leftovers.push_back(id);
    }
}

// Syncs one root and its tree: what it shows now replaces what its record held. A root that left
// the grids shows nothing. A dynamic root, or one whose sync changed the scene, is synced again the
// next frame: what changes keeps being synced while it changes, and a root that leaves the update
// lists is synced once more.
void syncRoot(Walk& w, world::IObject* root)
{
    const uint64_t changesBefore = gs::changeCount();
    RootRecord& record = w.records[root];
    const unsigned int id = root->getObjectId();
    if (record.id != id)
    {
        // A new object at the address of one the walk knew: that one's geometries are gone, and
        // their instances with them.
        record.id = id;
        record.shown.clear();
    }
    w.root = root;
    w.scratch.clear();
    if (inGrid(root))
        visit(w, root, CullScope(), true);
    collectLeftovers(w, root, record);
    record.shown.swap(w.scratch);
    w.root = nullptr;
    if (gs::changeCount() != changesBefore || std::binary_search(w.dynamic.begin(), w.dynamic.end(), root))
        w.againNext.push_back(Again{id, root});
}

// The check mode's report (gpuscene::beginDryRun): a hand-over of the full walk that would have
// changed the scene.
void checkReport(gs::InstanceId, const char* what, void* user)
{
    Walk& w = *static_cast<Walk*>(user);
    world::IObject* const object = w.checkObject;
    ++w.checkDiffers;
    CheckMiss& miss = w.misses[object];
    if (miss.last + 1 < w.frame || miss.first == 0)
    {
        miss.first = w.frame;
        miss.logged = false;
        w.missWhat[object].clear();
    }
    miss.last = w.frame;
    std::string& whatList = w.missWhat[object];
    if (whatList.find(what) == std::string::npos)
    {
        if (!whatList.empty())
            whatList += ", ";
        whatList += what;
    }
}

bool checkEnabled()
{
    static const bool enabled = [] {
        const char* const env = std::getenv("BF2_REND_VK_WALK_CHECK");
        return env && env[0] == '1';
    }();
    return enabled;
}

// The check mode: the full M5.2 walk over every root, as a dry run of the scene, after the split
// walk; logs, once per lasting difference, each object whose hand-over would have changed the scene
// for longer than the sweep's delay.
void check(Walk& w, world::ObjectManager* manager)
{
    const ::rendvk::scene::CpuTimer timer("scene walk check");
    queryRoots(w, manager);
    w.checking = true;
    w.checkShown.clear();
    gs::beginDryRun(&checkReport, &w);
    for (world::IObject* root : w.roots)
        visit(w, root, CullScope(), true);
    // Shown by the split walk but by no sync of the full one: it would have hidden them.
    std::sort(w.checkShown.begin(), w.checkShown.end(),
              [](gs::InstanceId a, gs::InstanceId b) { return a.index < b.index; });
    for (const auto& entry : w.records)
        for (const gs::InstanceId id : entry.second.shown)
        {
            const Slot& slot = w.slots[id.index];
            if (slot.owner != entry.first || slot.generation != id.generation)
                continue;
            const auto it = std::lower_bound(w.checkShown.begin(), w.checkShown.end(), id,
                                             [](gs::InstanceId a, gs::InstanceId b) { return a.index < b.index; });
            if (it != w.checkShown.end() && it->index == id.index)
                continue;
            w.checkObject = entry.first;
            gs::setHidden(id, true);
        }
    gs::endDryRun();
    w.checking = false;
    w.checkObject = nullptr;

    for (auto it = w.misses.begin(); it != w.misses.end();)
    {
        CheckMiss& miss = it->second;
        if (miss.last != w.frame)
        {
            w.missWhat.erase(it->first);
            it = w.misses.erase(it);
            continue;
        }
        const uint64_t lasted = w.frame - miss.first + 1;
        w.longestMiss = std::max(w.longestMiss, lasted);
        if (lasted > kCheckTolerance && !miss.logged)
        {
            miss.logged = true;
            // The object may be gone when the difference is a hidden one of a root that left;
            // only a live registered object is named.
            world::IObject* const object = it->first;
            const auto record = w.records.find(object);
            world::IObject* const live = record != w.records.end()
                                             ? manager->getRegisteredObject(static_cast<int>(record->second.id))
                                             : object;
            if (live == object && object)
                std::fprintf(stderr, "[rend-vk] walk check: differs for more than %llu frames: %s (template class 0x%08X, id %u): %s\n",
                             static_cast<unsigned long long>(kCheckTolerance), object->getTemplate()->getName().c_str(),
                             object->getTemplate()->getClassID(), object->getObjectId(), w.missWhat[object].c_str());
            else
                std::fprintf(stderr, "[rend-vk] walk check: differs for more than %llu frames: a root no longer registered: %s\n",
                             static_cast<unsigned long long>(kCheckTolerance), w.missWhat[object].c_str());
            std::fflush(stderr);
        }
        ++it;
    }
    if (::rendvk::gfx::Device* const device = ::rendvk::bridge::device())
    {
        device->addCount("scene walk check differs", w.checkDiffers);
        device->addCount("scene walk check longest", w.longestMiss);
    }
    w.checkDiffers = 0;
}

} // namespace

void sceneWalkNoteCullConstants()
{
    world::ObjectManager* const manager = static_cast<world::ObjectManager*>(static_cast<void*>(objectManager));
    if (!manager)
        return;
    Walk& w = walk();
    w.noted.cullConst = manager->getDistanceCullConst();
    w.noted.cullConstPco = manager->getDistanceCullConstPCO();
    w.noted.minCull = manager->getMinCullDistance();
    w.notedValid = true;
}

void sceneWalk(const std::vector<world::IObject*>& visible, const std::vector<world::IObject*>& drawn)
{
    world::ObjectManager* const manager = static_cast<world::ObjectManager*>(static_cast<void*>(objectManager));
    if (!manager)
        return;
    Walk& w = walk();
    {
    const ::rendvk::scene::CpuTimer timer("scene walk");
    ++w.frame;
    w.objects = w.geometries = w.pushes = w.shownCount = 0;
    w.visited.assign(visible.begin(), visible.end());
    w.visited.insert(w.visited.end(), drawn.begin(), drawn.end());
    std::sort(w.visited.begin(), w.visited.end());

    // The constants the engine's walk last culled with (sceneWalkNoteCullConstants), else, before its
    // first, the object manager's own.
    Constants k;
    if (w.notedValid)
        k = w.noted;
    else
    {
        k.cullConst = manager->getDistanceCullConst();
        k.cullConstPco = manager->getDistanceCullConstPCO();
        k.minCull = manager->getMinCullDistance();
    }
    const bool constantsChanged = !w.constantsKnown || k.cullConst != w.constants.cullConst
                                  || k.cullConstPco != w.constants.cullConstPco || k.minCull != w.constants.minCull;
    if (constantsChanged)
    {
        std::fprintf(stderr, "[rend-vk] scene walk: cull constants %g, %g for soldiers and vehicles, minimum %g m\n",
                     k.cullConst, k.cullConstPco, k.minCull);
        std::fflush(stderr);
    }
    w.constants = k;
    w.constantsKnown = true;

    // This frame's roots: those of the update lists' objects and of the objects the engine's walk
    // visited; the last frame's dynamic roots and those its syncs changed (syncRoot); the sweep's
    // share of the rest; and, when the sweep is refreshed, every root without a record (new objects,
    // a new level). Changed cull constants sync every root.
    w.due.clear();
    w.leftovers.clear();
    for (const auto& entry : manager->updateObjectsView())
        w.due.push_back(rootOf(entry.second));
    for (const auto& entry : manager->frameUpdateObjectsView())
        w.due.push_back(rootOf(entry.second));
    w.dynamic.assign(w.due.begin(), w.due.end());
    std::sort(w.dynamic.begin(), w.dynamic.end());
    // The roots to sync again: still registered, or gone from the registry (destroyed, or taken into
    // the object cache), when their instances are hidden now rather than at the sweep's refresh.
    for (const Again& a : w.again)
    {
        if (manager->getRegisteredObject(static_cast<int>(a.id)) == a.object)
        {
            w.due.push_back(a.object);
            continue;
        }
        const auto record = w.records.find(a.object);
        if (record != w.records.end() && record->second.id == a.id)
        {
            collectLeftovers(w, a.object, record->second);
            w.records.erase(record);
        }
    }
    w.again.clear();
    for (world::IObject* object : w.visited)
        w.due.push_back(rootOf(object));

    // The sweep: one bucket a frame, refreshed from the grids at the start of each pass.
    const uint32_t bucket = static_cast<uint32_t>(w.frame % kSweepFrames);
    const bool refresh = constantsChanged || !w.swept || bucket == 0;
    if (refresh)
    {
        queryRoots(w, manager);
        for (std::vector<unsigned int>& b : w.sweep)
            b.clear();
        for (world::IObject* root : w.roots)
        {
            const unsigned int id = root->getObjectId();
            w.sweep[id % kSweepFrames].push_back(id);
            if (constantsChanged || w.records.find(root) == w.records.end())
                w.due.push_back(root);
        }
        w.swept = true;
    }
    for (const unsigned int id : w.sweep[bucket])
        if (world::IObject* const object = manager->getRegisteredObject(static_cast<int>(id)))
            w.due.push_back(rootOf(object));

    std::sort(w.due.begin(), w.due.end());
    w.due.erase(std::unique(w.due.begin(), w.due.end()), w.due.end());
    for (world::IObject* root : w.due)
        syncRoot(w, root);
    w.again.swap(w.againNext);

    // At a refresh, the records of objects that are no longer roots in the grids (destroyed, taken
    // into the object cache or under another object) go, their instances as leftovers.
    if (refresh)
        for (auto it = w.records.begin(); it != w.records.end();)
        {
            if (std::binary_search(w.roots.begin(), w.roots.end(), it->first))
            {
                ++it;
                continue;
            }
            collectLeftovers(w, it->first, it->second);
            it = w.records.erase(it);
        }

    // What a synced root showed before but no sync showed this frame is hidden: under a hidden
    // object, out of the grids, or refused by its type's switches. An instance taken over by another
    // root this frame was stamped by its sync.
    for (const gs::InstanceId id : w.leftovers)
    {
        Slot& slot = w.slots[id.index];
        if (slot.generation == id.generation && slot.frame != w.frame)
        {
            gs::setHidden(id, true);
            slot.owner = nullptr;
        }
    }

    if (::rendvk::gfx::Device* const device = ::rendvk::bridge::device())
    {
        device->addCount("scene walk roots", static_cast<uint64_t>(w.due.size()));
        device->addCount("scene walk objects", w.objects);
        device->addCount("scene walk geometries", w.geometries);
        device->addCount("scene walk shown", w.shownCount);
        device->addCount("scene walk pushes", w.pushes);
        device->addCount("scene walk records", static_cast<uint64_t>(w.records.size()));
    }
    }
    if (checkEnabled())
        check(w, manager);
}

} // namespace geom
} // namespace hfe
} // namespace dice
