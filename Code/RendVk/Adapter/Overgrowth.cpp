// rend-rewrite M5.5: the engine adapter's overgrowth, the Vulkan build's OverGrowth. Retail layer
// (README, Rules). Design: docs/subsystems/renderer/ (M5.5).
//
// The Vulkan flavour replaces the retail overgrowth's translation units (Geom/Overgrowth/
// OverGrowth.cpp, OverGrowthLoad.cpp, OverGrowthCells.cpp, OverGrowthCellRender.cpp and
// OverGrowthRender.cpp) with this one. It defines the class Geom/Overgrowth/OverGrowth.h declares,
// so the renderer finds the object where it did: created at the level's pre-load, its resources
// pre- and post-loaded by the resource manager, its console rows (OverGrowthConsole.cpp, which
// stays) and the video options' quality scale on the same fields, deleted at the level's unload.
//
// Every vanilla tree is a placed object with Object.isOvergrowth set (M5 decision 1). The game
// image only adopts them: at the pre-load each such object's geometry component is cleared, as
// retail's addStaticObjects does, so the engine adapter's walk (Adapter/SceneWalk.h) no longer meets
// it, and its tree is kept here. At the post-load, once the templates and their textures have
// loaded, each tree becomes one GPU-scene instance of its template's imported mesh (Import/
// StaticMesh.h), placed by the object's transform, live without a touch (decision 2):
//
// - its cull: the view distance (Overgrowth.viewDistance times viewDistanceScale) becomes the cull
//   size of the tree's radius, so the tree draws to that distance unmagnified, further when zoomed
//   (decision 11), with a narrow dithered fade in place of retail's cell fade;
// - its visibility: OvergrowthShadowmap.raw sampled at the tree, f, as retail's vegetation lighting
//   uses it: the sun times f squared, the sky times f.
//
// Nothing is handed to the scene per frame. render() is the frame's one call: it compares the
// renderer's drawOvergrowth switch and the view distance with what the instances hold and changes
// them only when either changed. The instances leave at clear(), on the level's unload.
//
// What is not native: retail's camera cells, patches and generated overgrowth (the editor's),
// its "_lod" cell meshes (the scene's generated levels stand in; M5.12 brings impostors), its atlas,
// its density map and its occlusion queries. The slots only retail's own cells and load reach stop
// with a log line; the editor's console commands (painting, exports, save, regeneration) log and
// change nothing. The shadow collection is M6's. Retail's helpers that are shared come from the
// same bodies retail builds (OverGrowthTables.inc, OverGrowthShared.inc).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/PluginAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"
#include "../../RendDX9Abi/HostFileAbi.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/EngineFile.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../BF2/Core/Ids.h"
#include "../../BF2/Core/StringUtil.h"
#include "../../BF2/Game/Objects/IObject.h"
#include "../../BF2/Game/Objects/ObjectLayoutAccess.h"
#include "../../BF2/Geom/IGeometryTemplate.h"
#include "../../BF2/Geom/MeshTemplate.h"
#include "../../BF2/Geom/StaticMesh.h"
#include "../../BF2/Geom/StaticMeshTemplate.h"
#include "../../BF2/Geom/Overgrowth/OverGrowth.h"
#include "../../BF2/Math/Mat4.h"
#include "../../BF2/Physics/Heightmap.h"
#include "../../BF2/Physics/HeightmapCluster.h"
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/RendDX9Math.h"
#include "../../BF2/Scene/Object/ObjectManager.h"

#include "../GpuScene/GpuScene.h"
#include "../Import/StaticMesh.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <new>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace dice {
namespace hfe {

// PluginEntry.cpp - the host ObjectManager singleton.
extern IBase* objectManager;

namespace geom {

#include "../../BF2/Geom/Overgrowth/OverGrowthTables.inc"  // the tables, the path and the plain fields
#include "../../BF2/Geom/Overgrowth/OverGrowthShared.inc"  // the shadow-map sampling, the basis helper

namespace {

namespace gs = ::rendvk::gpuscene;

// The template class id of static meshes (BF2Render.cpp, setLods); every tree is one.
constexpr unsigned int kStaticClass = 0x870CA653u;

// The renderer's drawOvergrowth switch (RendererConsole.cpp, 0x6A7).
constexpr unsigned int kDrawOvergrowth = 0x6A7u;

bool drawOvergrowth()
{
    return ::dice::hfe::dx9rend::rendererTailByte(kDrawOvergrowth) != 0;
}

// The fade at the view distance, as a share of the squared distance on either side: about 2.5% of
// the distance, 12 m at 500 m, near retail's cell fade (12 m).
constexpr float kFadeBand = 0.05f;

// A geometry instance's own slots (RendDX9's objects, retail order): +0x00 addRef, +0x08 release,
// +0x38 its template (OverGrowthLoad.cpp's geometrySlot).
inline void* geometrySlot(void* geometry, unsigned int offset)
{
    return (*reinterpret_cast<void***>(geometry))[offset / 4];
}
void geometryAddRef(void* geometry)
{
    typedef int (__thiscall* Fn)(void*);
    reinterpret_cast<Fn>(geometrySlot(geometry, 0x00))(geometry);
}
void geometryRelease(void* geometry)
{
    typedef int (__thiscall* Fn)(void*);
    reinterpret_cast<Fn>(geometrySlot(geometry, 0x08))(geometry);
}
IGeometryTemplate* geometryTemplateOf(void* geometry)
{
    typedef void* (__thiscall* Fn)(void*);
    return static_cast<IGeometryTemplate*>(reinterpret_cast<Fn>(geometrySlot(geometry, 0x38))(geometry));
}

// One adopted tree: its template, its transform and its shadow-map sample, and its scene instance
// once registered.
struct Tree
{
    unsigned int objectId = 0;  // for the check mode
    StaticMeshTemplate* t = nullptr;
    Mat4 transform;
    float shadow = 1.0f;
    float radius = 0.0f;  // of a sphere about its origin holding it, swaying included
    gs::InstanceId instance;
};

// The adapter's state beside the retail fields of its object.
struct Trees
{
    std::vector<Tree> trees;
    // Per template, the geometry instance of the first tree adopted with it, kept referenced so the
    // template stays used (and so loaded) after the objects let theirs go, as retail's geometry table
    // keeps one.
    std::map<StaticMeshTemplate*, void*> held;
    bool registered = false;
    bool hidden = false;     // the drawOvergrowth switch, as the instances hold it
    float distance = -1.0f;  // the cull distance the instances hold
    uint64_t frames = 0;     // render() calls since registering, for the check mode
};

std::unordered_map<const OverGrowth*, Trees>& states()
{
    static std::unordered_map<const OverGrowth*, Trees> s;
    return s;
}

Trees& state(const OverGrowth* self)
{
    return states()[self];
}

// A slot that only retail's own overgrowth reaches (its cells, patches and load): reaching one is a
// bug in the adapter.
[[noreturn]] void notNative(const char* method)
{
    std::fprintf(stderr, "[FRONTIER] dice::hfe::geom::OverGrowth::%s is not part of the native overgrowth (M5.5); "
                         "stopping\n", method);
    std::fflush(stderr);
    std::abort();
}

// An editor command the native overgrowth does not do: logged, nothing changes.
void editorOnly(const char* command)
{
    std::fprintf(stderr, "[rend-vk] overgrowth: %s is the editor's; not done in the Vulkan build (the editor "
                         "stays on RendDX9)\n", command);
    std::fflush(stderr);
}

// The tree's radius: the farthest corner of its lod-0 bounds from its origin, grown by the wind's
// reach and scaled by the transform's largest axis (the generated overgrowth's transforms carry
// scale).
float treeRadius(const StaticMeshTemplate& t, const Mat4& m)
{
    float reach2 = 0.0f;
    if (!t.m_geoms.empty() && !t.m_geoms[0].lods.empty())
    {
        const MeshBounds& b = t.m_geoms[0].lods[0].bounds;
        const float x = std::max(std::fabs(b.min.x), std::fabs(b.max.x));
        const float y = std::max(std::fabs(b.min.y), std::fabs(b.max.y));
        const float z = std::max(std::fabs(b.min.z), std::fabs(b.max.z));
        reach2 = x * x + y * y + z * z;
    }
    float scale2 = 0.0f;
    for (int r = 0; r < 3; ++r)
        scale2 = std::max(scale2, m.m[4 * r] * m.m[4 * r] + m.m[4 * r + 1] * m.m[4 * r + 1] +
                                      m.m[4 * r + 2] * m.m[4 * r + 2]);
    return (std::sqrt(reach2) + t.m_import.windReach) * std::sqrt(scale2);
}

// The cull of a tree at the view distance `distance` (gpuscene::Cull): its projected size at that
// distance, unmagnified.
gs::Cull treeCull(const Tree& tree, float distance)
{
    gs::Cull cull;
    cull.radius = tree.radius;
    cull.size = distance > 0.0f ? tree.radius / distance : 0.0f;
    cull.keepDistance = 0.0f;
    cull.fadeBand = kFadeBand;
    return cull;
}

float cullDistance(const OverGrowth* self)
{
    return self->m_viewDistance * self->m_viewDistanceScale;
}

world::IHeightmapCluster* heightmapCluster()
{
    return static_cast<world::IHeightmapCluster*>(static_cast<void*>(
        ::dice::hfe::classManager->getSingleton(renddx9abi::HostString("HeightmapCluster"))));
}

std::string concat(const std::string& left, const char* right)
{
    std::string result(left);
    result += right;
    return result;
}

// The primary heightmap's size and scale, and the shadow map: what retail's initialize reads that
// the trees need (the density map drives only the editor's generation).
void loadShadowMap(OverGrowth* self)
{
    world::IHeightmapCluster* const cluster = heightmapCluster();
    self->m_cluster = cluster;
    self->m_heightmap = cluster->getPrimaryHeightmap();
    int sizeX = 0;
    int sizeZ = 0;
    self->m_heightmap->getSize(sizeX, sizeZ);
    self->m_mapWidth = static_cast<unsigned int>(sizeX);
    self->m_mapHeight = static_cast<unsigned int>(sizeZ);
    const unsigned int bytes = self->m_mapWidth * self->m_mapHeight;
    self->m_shadowMap = static_cast<unsigned char*>(::renddx9abi::engineAlloc(bytes));
    std::memset(self->m_shadowMap, 0xFF, bytes);
    const std::string path = concat(self->m_path, "OvergrowthShadowmap.raw");
    if (::renddx9abi::engineFileExists(path))
    {
        unsigned int read = 0;
        ::dice::hfe::fileManager->readFile(renddx9abi::toHostString(path), self->m_shadowMap, bytes, read);
    }
    self->m_initialized = 1;
}

// Retail's addStaticObjects in the adapter's terms: every object with isOvergrowth and a geometry
// is adopted (its geometry component cleared) and kept as a tree.
void adopt(OverGrowth* self, Trees& s)
{
    std::map<unsigned int, world::IObject*>& objects =
        reinterpret_cast<world::ObjectManager*>(::dice::hfe::objectManager)->getAllObjectsFromGrid();
    uint32_t skipped = 0;
    for (const auto& entry : objects)
    {
        world::IObject* const object = entry.second;
        void* const geometry = world::object_detail::LayoutAccess::geometry(object);
        if (!object->getIsOvergrowth() || !geometry)
            continue;
        IGeometryTemplate* const t = geometryTemplateOf(geometry);
        if (!t || t->getClassId() != kStaticClass)
        {
            ++skipped;
            continue;
        }
        Tree tree;
        tree.objectId = object->getObjectId();
        tree.t = static_cast<StaticMeshTemplate*>(static_cast<void*>(t));
        tree.transform = object->getAbsoluteTransformation();
        tree.shadow = sampleShadow(self, tree.transform.m[12], tree.transform.m[14]);
        if (s.held.find(tree.t) == s.held.end())
        {
            geometryAddRef(geometry);
            s.held[tree.t] = geometry;
        }
        s.trees.push_back(tree);
        object->setComponent(IID_IGeometry, 0);
    }
    ::renddx9abi::logf("[rend-vk] overgrowth: adopted %u trees of %u templates%s", unsigned(s.trees.size()),
                       unsigned(s.held.size()), skipped ? " (some geometries were not static meshes, left)" : "");
    if (skipped)
        ::renddx9abi::logf("[rend-vk] overgrowth: %u isOvergrowth objects left alone: not static meshes", skipped);
}

// Registers every tree as a scene instance, once the templates' meshes are imported.
void registerTrees(OverGrowth* self, Trees& s)
{
    s.hidden = !drawOvergrowth();
    s.distance = cullDistance(self);
    uint32_t added = 0, missing = 0;
    float largest = 0.0f;
    for (Tree& tree : s.trees)
    {
        const gs::MeshId mesh = tree.t->m_import.mesh;
        const uint32_t variant = ::rendvk::retail::staticVariant(*tree.t, 0, 0, false);
        if (!gs::alive(mesh) || variant == ~0u)
        {
            ++missing;
            continue;
        }
        tree.radius = treeRadius(*tree.t, tree.transform);
        largest = std::max(largest, tree.radius);
        gs::InstanceDesc desc;
        desc.mesh = mesh;
        desc.variant = variant;
        desc.transform = tree.transform.m;
        desc.visibility.sun = tree.shadow * tree.shadow;
        desc.visibility.sky = tree.shadow;
        desc.cull = treeCull(tree, s.distance);
        desc.hidden = s.hidden || s.distance <= 0.0f;
        tree.instance = gs::addInstance(desc);
        if (tree.instance)
            ++added;
        else
            ++missing;
    }
    s.registered = true;
    ::renddx9abi::logf("[rend-vk] overgrowth: %u tree instances, %u not made (no scene mesh); view distance %.0f m, "
                       "largest radius %.1f m%s",
                       added, missing, s.distance, largest, s.hidden ? "; hidden (drawOvergrowth 0)" : "");
}

// The check mode (BF2_REND_VK_TREE_CHECK=1): each tree's object, looked up by its id, against its
// instance. Its current transform is handed to the scene in a dry run (gpuscene::beginDryRun), so
// any difference is reported rather than made; an object that is gone or has a geometry again (the
// engine adapter's walk would then draw it a second time) is counted too, and so are the objects
// that keep their collision mesh (the adoption clears only the geometry, as retail's does).
bool checkEnabled()
{
    static const bool enabled = [] {
        const char* const env = std::getenv("BF2_REND_VK_TREE_CHECK");
        return env && env[0] == '1';
    }();
    return enabled;
}

void checkReport(gs::InstanceId, const char*, void* user)
{
    ++*static_cast<uint32_t*>(user);
}

void check(const Trees& s)
{
    world::ObjectManager* const manager = reinterpret_cast<world::ObjectManager*>(::dice::hfe::objectManager);
    uint32_t live = 0, gone = 0, withGeometry = 0, colliding = 0, differ = 0;
    gs::beginDryRun(&checkReport, &differ);
    for (const Tree& tree : s.trees)
    {
        if (gs::alive(tree.instance))
            ++live;
        world::IObject* const object = manager->getRegisteredObject(static_cast<int>(tree.objectId));
        if (!object || object->getObjectId() != tree.objectId)
        {
            ++gone;
            continue;
        }
        if (world::object_detail::LayoutAccess::geometry(object))
            ++withGeometry;
        if (world::object_detail::LayoutAccess::collisionMesh(object))
            ++colliding;
        gs::setTransform(tree.instance, object->getAbsoluteTransformation().m);
    }
    gs::endDryRun();
    ::renddx9abi::logf("[rend-vk] overgrowth check: %u trees, %u instances live, %u transforms differ, %u objects "
                       "gone, %u with a geometry again, %u with a collision mesh",
                       unsigned(s.trees.size()), live, differ, gone, withGeometry, colliding);
}

void removeTrees(Trees& s)
{
    uint32_t removed = 0;
    for (Tree& tree : s.trees)
        if (gs::alive(tree.instance))
        {
            gs::removeInstance(tree.instance);
            ++removed;
        }
    if (!s.trees.empty())
        ::renddx9abi::logf("[rend-vk] overgrowth: %u tree instances removed", removed);
    s.trees.clear();
    for (const auto& held : s.held)
        geometryRelease(held.second);
    s.held.clear();
    s.registered = false;
    s.distance = -1.0f;
    s.frames = 0;
}

} // anonymous namespace

// Construction: the fields retail's constructor sets that the console and the video options read.
OverGrowth::OverGrowth()
{
    m_cameraPosition.x = 0.0f;
    m_cameraPosition.y = 0.0f;
    m_cameraPosition.z = 0.0f;
    m_gridSize = 10;
    m_cellSize = 0.0f;
    m_randomSeed = 0x759DC150;
    m_enabled = 1;
    m_unresolved1D = 0;
    m_initialized = 0;
    m_pad1F = 0;
    m_fadeBand = 0.3f;
    m_viewDistanceScale = 1.0f;
    m_heightFadeDistance = 1.0f;
    m_minimumHeightFade = 0.4f;
    m_cellFadeDistance = 12.0f;
    m_reseatCells = 0;
    m_extentX = 0.0f;
    m_extentZ = 0.0f;
    m_originX = 0.0f;
    m_originZ = 0.0f;
    m_patchOrigin.x = 0.0f;
    m_patchOrigin.y = 0.0f;
    m_patchOrigin.z = 0.0f;
    m_mapWidth = 0;
    m_mapHeight = 0;
    m_densityMap = 0;
    m_shadowMap = 0;
    m_loaded = 0;
    m_heightmap = 0;
    m_cluster = 0;
    m_reloading = 0;
    m_closeDistance = 0.0f;
    m_unresolvedD0 = 0;
    m_drawNear = 1;
    m_updateBeforeRender = 1;
    m_patchCountX = 0;
    m_patchCountZ = 0;
    m_patches = 0;
    m_cells = 0;
    m_activeMaterial = 0;
    m_activeType = 0;
    m_editorEnable = 0;
    m_unresolvedF1 = 0;
    m_lodTimer = 0.0f;
    m_atlas = 0;
    m_atlasPage = 0;
    m_closeDistPercentage = 0.15f;
    m_closeDistFade = 0.3f;
    m_qualityScale = 1.0f;
    m_viewDistance = 500.0f;
    for (int i = 0; i < 2; ++i)
    {
        m_streamVertexCounts[i] = 0;
        m_streamIndexCounts[i] = 0;
    }
    for (float& coverage : m_materialCoverageMax)
        coverage = 0.0f;
}

OverGrowth::~OverGrowth()
{
    OverGrowth::clear();
    m_materials.clear();
    states().erase(this);
}

void OverGrowth::operator delete(void* memory) noexcept
{
    ::renddx9abi::engineFree(memory);
}

OverGrowth* createOverGrowth()
{
    void* const memory = ::renddx9abi::engineAlloc(sizeof(OverGrowth));
    return memory ? ::new (memory) OverGrowth() : 0;
}

// The trees leave the scene, the kept geometries are released and the shadow map freed. The tables
// (materials and types) stay outside a regeneration, as retail's clear keeps them only while
// reloading; here they go with the object.
void OverGrowth::clear()
{
    removeTrees(state(this));
    ::renddx9abi::engineFree(m_densityMap);
    m_densityMap = 0;
    ::renddx9abi::engineFree(m_shadowMap);
    m_shadowMap = 0;
    m_initialized = 0;
    m_loaded = 0;
}

void OverGrowth::preLoadResources()
{
    if (m_path.empty())
        return;
    loadShadowMap(this);
    if (!m_editorEnable)
        adopt(this, state(this));
}

void OverGrowth::postLoadResources()
{
    if (m_path.empty())
        return;
    Trees& s = state(this);
    if (!s.registered)
        registerTrees(this, s);
    m_loaded = 1;
}

// The frame's one call (the world half, Scene/BF2RenderWorld.inc): the drawOvergrowth switch and the
// view distance, handed to the instances when either changed.
void OverGrowth::render(IRenderView* view, float time)
{
    (void)view;
    (void)time;
    Trees& s = state(this);
    if (!s.registered)
        return;
    if (checkEnabled() && s.frames++ % 600 == 0)
        check(s);
    const bool hidden = !drawOvergrowth();
    const float distance = cullDistance(this);
    if (hidden == s.hidden && distance == s.distance)
        return;
    for (const Tree& tree : s.trees)
    {
        gs::setCull(tree.instance, treeCull(tree, distance));
        gs::setHidden(tree.instance, hidden || distance <= 0.0f);
    }
    s.hidden = hidden;
    s.distance = distance;
}

// Retail's stores the distance and rebuilds its patch grid; the trees read the distance at the next
// render().
void OverGrowth::setViewDistance(float distance)
{
    m_viewDistance = distance;
    m_cellSize = distance / static_cast<float>(m_gridSize / 2 - 1);
}

float OverGrowth::getViewDistance() const
{
    return m_viewDistance;
}

// Overgrowth.preLoad, which each level's Overgrowth.con runs after the path: retail resolves the
// types' geometries and loads the cells' atlas, neither of which the trees use.
void OverGrowth::preLoad()
{
    std::fprintf(stderr, "[rend-vk] overgrowth: preLoad skipped (retail's cell atlas and generated types)\n");
    std::fflush(stderr);
}

// The editor's commands.
void OverGrowth::save() { editorOnly("Overgrowth.save"); }
void OverGrowth::generateAtlas() { editorOnly("Overgrowth.generateAtlas"); }
void OverGrowth::reload() { editorOnly("Overgrowth regeneration (generateAll, OvergrowthType.* after load)"); }
void OverGrowth::paintMaterial(float, float, float, unsigned char) { editorOnly("Overgrowth.paintMaterial"); }
void OverGrowth::paintShadowmap(float, float, float, unsigned char) { editorOnly("Overgrowth.paintShadowmap"); }
void OverGrowth::exportToTerrainTexture() { editorOnly("Overgrowth.exportToTerrainTexture"); }
void OverGrowth::exportShadowmapToTerrainTexture() { editorOnly("the overgrowth shadow-map overlay"); }

// Retail's cells, patches and generation.
void OverGrowth::initialize() { notNative("initialize"); }
void OverGrowth::update(IRenderView*) { notNative("update"); }
void OverGrowth::rebuildCells() { notNative("rebuildCells"); }
unsigned int OverGrowth::sampleDensity(float, float) { notNative("sampleDensity"); }
void OverGrowth::updateCells(IRenderView*) { notNative("updateCells"); }
OverGrowthCell* OverGrowth::getCell(int, int) { notNative("getCell"); }
void OverGrowth::buildCell(OverGrowthCell*, OverGrowthInstanceVector*) { notNative("buildCell"); }
void OverGrowth::collectCell(OverGrowthCell*, OverGrowthInstanceVector*) { notNative("collectCell"); }
void OverGrowth::updateCell(OverGrowthCell*, OverGrowthInstanceVector*, bool) { notNative("updateCell"); }
void OverGrowth::placeInstance(OverGrowthType*, Vec3*, OverGrowthInstance*) { notNative("placeInstance"); }
void OverGrowth::populatePatch(OverGrowthPatch*) { notNative("populatePatch"); }
// Only the light manager's shadow-map pass calls it, which the Vulkan build does not run: the trees
// cast into the sun's native cascades as scene instances (M6.6, Shadow/Shadow.h).
void OverGrowth::collectShadowGeometry(const std::vector<LightShadowRecord>*, const Frustum*, Frustum*,
                                       std::vector<void*>*)
{
    notNative("collectShadowGeometry (replaced by the native cascades, M6.6)");
}

// The geometry table stays empty in the adapter; its records' destructor is retail's.
OverGrowthGeometryRecord::~OverGrowthGeometryRecord()
{
    if (geometry)
        geometryRelease(geometry);
    for (unsigned int i = 0; i < pool.size(); ++i)
        geometryRelease(pool[i]);
}

} // namespace geom

namespace dx9rend {
extern void* g_OverGrowth;
// ResourceManager's calls (the level's post-load): the owner exists from DLL load and after every
// pre-load event.
void overGrowthPreLoadResources() { static_cast<geom::OverGrowth*>(g_OverGrowth)->preLoadResources(); }
void overGrowthPostLoadResources() { static_cast<geom::OverGrowth*>(g_OverGrowth)->postLoadResources(); }
} // namespace dx9rend

} // namespace hfe
} // namespace dice
