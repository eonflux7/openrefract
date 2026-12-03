// rend-rewrite M4.6: the engine adapter's terrain, the Vulkan build's Terrain. Retail layer (README,
// Rules). Design: docs/subsystems/renderer/ (M4.6).
//
// The Vulkan flavour replaces the retail terrain's translation units (Geom/Terrain.cpp,
// TerrainDraw.cpp, QuadPatch.cpp, SurroundingPatch.cpp and the editable terrain's) with this one.
// It defines the class Geom/Terrain.h declares, so the engine and the retail readers that remain
// find the object where they did: ModuleGeom registers createTerrain under `dice.hfe.geom.Terrain`,
// `terrain.create` publishes it and `terrain.load` loads it, and every caller reaches it through the
// same table and fields.
//
// It has no patches, ring geometry, LOD tables or culler. Its load reads what the surface and the
// retail readers need from terraindata.raw (Import/TerrainFile.h): the header into its fields, the
// detail and low-detail textures, and per patch and ring slot its maps; the ground (Ground/Ground.h)
// draws the terrain from the heightmap cluster's heights (Import/TerrainHeights.h) with the surfaces
// the import makes from those maps (Import/Terrain.h). What the object keeps:
//
// - its settings and their console semantics as retail has them: the sun and GI colours (stored at a
//   quarter and a half, clamped), the ambient and GI high and low colours, the far tiling, the water's
//   colours, scroll, speed, normal map and specular values, the draw gates and the render style. The
//   lighting, roads and undergrowth read them; since M5.11 the water's settings become the native
//   water's (Import/Water.h) each frame they change, and the sea is placed where it drew its water;
// - the terrain quality: setLowQuality reloads or drops the detail textures and detail maps as
//   retail's reloadForLowQuality does, and the surface's layers and weights follow.
//
// The culler's LOD switch distance, which the video options set, has no counterpart: the ground's
// ranges follow the view. The slots that only retail's own load and draw reach stop with a log line.
// Retail's helpers that other code shares come from the same bodies retail builds (the .inc files).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/PluginAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"
#include "../../RendDX9Abi/HostFileAbi.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../BF2/Core/EventManager.h"
#include "../../BF2/Game/Objects/Visual/LightSource.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/Geom/QuadPatch.h"
#include "../../BF2/Geom/MeshTemplate.h"
#include "../../BF2/Geom/XpLightManager.h"
#include "../../BF2/Math/Frustum.h"
#include "../../BF2/Physics/Heightmap.h"
#include "../../BF2/Physics/HeightmapCluster.h"
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/Ra/RaShader.h"
#include "../../BF2/RendDX9/Texture.h"
#include "../../BF2/RendMisc/IRenderer.h"

#include "../Ground/Ground.h"
#include "../Import/Terrain.h"
#include "../Import/TerrainFile.h"
#include "../Import/Water.h"
#include "../Particle/Particle.h"
#include "../Scene/Scene.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <sstream>
#include <string>
#include <vector>

namespace dice {
namespace hfe {

namespace dx9rend {
extern void* g_rendererBase;  // RendDX9Init.cpp, the Renderer object (terrainRendererStat)
} // namespace dx9rend

namespace geom {

extern LightManager* g_LightManager;  // ModuleGeom.cpp (terrainShadowRecords)

#include "../../BF2/Geom/TerrainShared.inc"      // the origin scratch, the raw reader, the detail record, the texture release
#include "../../BF2/Geom/TerrainDrawShared.inc"  // the renderer's statistics, the shadow records, the box test, the sky light
#include "../../BF2/Geom/TerrainAabb.inc"        // the bounds record

namespace {

const unsigned int kTerrainClassId = 821004u;  // dice.hfe.geom.Terrain
const unsigned int kTerrainIid = 820004u;

inline float bits(unsigned int u)
{
    float f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

inline ::dice::hfe::world::IHeightmapCluster* heightmapCluster()
{
    IBase* const found = ::dice::hfe::classManager->getSingleton(::renddx9abi::HostString("HeightmapCluster"));
    return static_cast< ::dice::hfe::world::IHeightmapCluster*>(static_cast<void*>(found));
}

// A slot only retail's own terrain reaches: its load builds the geometry the native terrain does
// not have, its draw passes are the ground's. Reaching one is a bug in the adapter.
[[noreturn]] void notNative(const char* method)
{
    std::fprintf(stderr, "[rend-vk] terrain: %s is not part of the native terrain (M4.6); stopping\n", method);
    std::fflush(stderr);
    std::abort();
}

void clamp01(Vec3& c)
{
    float* const v = &c.x;
    for (int i = 0; i < 3; ++i)
    {
        float x = v[i];
        if (x >= 1.0f)
            x = 1.0f;
        if (!(x >= 0.0f))
            x = 0.0f;
        v[i] = x;
    }
}

RaMaterialParameters& material(const Terrain& t)
{
    return *static_cast<RaMaterialParameters*>(t.m_materialParameters);
}

} // anonymous namespace

// Construction: the fields retail's constructor sets that the object's readers see, the water's
// material block (its specular colour and power, the console's water point colour) and its record
// (colour, transparency and reflectivity above and below the water: 1, 1, 1, 0.8, 0.5, 0.5, 0.5).
// No shader, technique, declaration or listener: nothing of the D3D9 terrain is made.
Terrain::Terrain()
{
    m_renderPath = 0;
    m_refCount = 1;
    m_primaryWorldScale.x = 2.0f;
    m_primaryWorldScale.y = bits(0x3B23D70Au);  // 0.0025
    m_primaryWorldScale.z = 2.0f;
    m_secondaryWorldScale.x = 8.0f;
    m_secondaryWorldScale.y = 1.0f;
    m_secondaryWorldScale.z = 8.0f;
    m_fileWord2C = 0;
    m_maxHeight = 0.0f;
    m_minHeight = 0.0f;
    m_patchSize = 128;
    m_subdividePatches = 1;
    m_patchCount = 0;
    m_patchDetailmapSize = 512;
    m_patchColormapSize = 512;
    m_lowDetailmapSize = 512;
    m_surroundingTextureSize = 512;
    m_terrainWaterColor.x = m_terrainWaterColor.y = m_terrainWaterColor.z = 0.0f;
    m_baseGridVertexBuffer = nullptr;
    m_legacyBaseGridTable = nullptr;
    m_lodIndexBuffer = nullptr;
    m_lodIndexCount = 0;
    m_sideVertexBuffer = m_cornerVertexBuffer = m_sideIndexBuffer = m_cornerIndexBuffer = m_sideVertexBuffer2 = nullptr;
    m_lodTables = nullptr;
    m_effect = nullptr;
    m_surroundingDeclaration = m_surroundingFullDeclaration = nullptr;
    m_flag2AC = 1;
    m_flag2AD = 1;
    m_lowDetailTexture = nullptr;
    m_heightmapCluster = nullptr;
    m_cameraHeightAboveTerrain = 0.0f;
    m_sunColor.x = m_sunColor.y = m_sunColor.z = 1.0f;
    m_giColor.x = bits(0x3ECCCCCDu);
    m_giColor.y = bits(0x3EB33333u);
    m_giColor.z = bits(0x3E99999Au);
    m_ambientColor.x = m_ambientColor.y = m_ambientColor.z = 0.0f;
    m_giColorHigh = m_ambientColor;
    m_giColorLow = m_ambientColor;
    m_detailTextureCount = 0;
    m_farSideTiling.x = 2.0f;
    m_farSideTiling.y = 2.0f;
    m_farTopTilingLow = 32.0f;
    m_farTopTilingHi = 16.0f;
    m_farYOffset = 0.0f;
    m_currentPass = 0;
    m_primaryHeightmap = nullptr;
    m_heightmapSizeX = m_heightmapSizeZ = 0;
    m_drawMain = 1;
    m_flag359 = 1;
    m_flag35A = 1;
    m_flag35B = 0;
    m_surroundingBuilt = 0;
    m_flag35D = 0;
    m_lowQualityB = 0;
    m_lowQuality = 0;
    m_drawDebugFlags = 0;
    m_flag364 = 0;
    m_indexBuffer = nullptr;
    m_patches = nullptr;
    for (SurroundingPatch*& s : m_surrounding)
        s = nullptr;
    m_renderStyle = 2;
    m_halfFloatSurrounding = 0;
    m_rawVersion = 0;
    m_rawHasVersion = 0;
    m_gridDeclaration = m_vertexDeclaration = nullptr;
    m_flag3B8 = 0;
    m_culler = nullptr;
    m_hiddenDetailLayer = -1;
    m_mergeDrawRanges = 1;
    for (int i = 0; i < 16; ++i)
        m_viewProj[i] = i % 5 == 0 ? 1.0f : 0.0f;
    for (float& c : m_cameraPosition)
        c = 0.0f;
    m_streamedPatchCount = 0;
    m_lightingDirty = 1;
    m_currentDetailLayer = -1;
    m_currentLod = -1;
    for (float& m : m_morphLimits)
        m = 0.0f;
    m_unresolved440 = -1.0f;
    m_indexBufferCount = 49152u;
    m_shadowGatherThreshold = 4.0f;
    m_shadowExtrusionScale = 4.0f;
    m_unresolved464 = 512;
    m_lodTablesFromFile = 0;
    m_unresolved46C = 0;
    m_indexBufferLocked = 0;
    m_indexBufferBits = nullptr;
    m_flag489 = 0;
    m_compactVertices = 0;
    m_lowDetailTextureMode = 0;
    m_waterGridGeometry = m_waterGridGeometryTemp = nullptr;
    std::memset(m_objectParameters, 0, sizeof(m_objectParameters));
    m_waterEnvMap = nullptr;
    m_waterAnimSpeed = 10.0f;
    m_waterScroll.x = m_waterScroll.y = bits(0x3DCCCCCDu);  // 0.1
    m_waterVolumeName = "watervolume";
    m_unresolved700 = 0.5f;
    m_waterQuality = -1;
    m_waterQualityApplied = 0;
    m_waterTechniqueMargin = 40.0f;
    m_waterTechnique = m_waterDistantTechnique = m_waterDistantTechnique2 = m_waterSurroundingTechnique = nullptr;
    m_waterTextureList = nullptr;
    m_water3D = 0;
    m_waterCullHeightOffset = 0.0f;
    m_waterObjectRingCursor = 0;
    m_waterObjectRing = nullptr;
    m_waterAlphaHeightMul = 0.0f;
    m_waterAlphaAdd = bits(0x3EA3D70Au);  // 0.32
    m_fileOffsetDetail = 0;
    m_fileOffsetPatches = 0;
    m_vkFile = nullptr;

    void* const block = ::renddx9abi::engineAlloc(sizeof(RaMaterialParameters));
    dx9rend::Ra::raMaterialParametersConstruct(block);
    m_materialParameters = block;
    RaMaterialParameters& m = material(*this);
    for (float& c : m.specularColor.value)
        c = 1.0f;
    m.specularPower.value = 65.0f;

    m_waterRecord = static_cast<float*>(::renddx9abi::engineAlloc(7 * sizeof(float)));
    const float water[7] = {1.0f, 1.0f, 1.0f, bits(0x3F4CCCCDu), 0.5f, 0.5f, 0.5f};
    std::memcpy(m_waterRecord, water, sizeof(water));
}

// The surface's instances and heights first, then the maps and textures they name.
Terrain::~Terrain()
{
    ::rendvk::retail::waterRelease();
    ::rendvk::retail::terrainRelease(*this);
    ::rendvk::retail::releaseTerrainFile(*this);
    dx9rend::Ra::raMaterialParametersDestroy(m_materialParameters);
    ::renddx9abi::engineFree(m_materialParameters);
    ::renddx9abi::engineFree(m_waterRecord);
}

void* Terrain::deletingDestructor(int flags)
{
    this->~Terrain();
    if (flags & 1)
        ::renddx9abi::engineFree(this);
    return this;
}

IBase* __fastcall createTerrain(unsigned int iid, IBase* outer)
{
    if (outer)
        return nullptr;
    void* const storage = ::renddx9abi::engineAlloc(sizeof(Terrain));
    Terrain* const self = new (storage) Terrain();
    void* const itf = self->queryInterface(iid);
    if (!itf)
        self->release();
    return static_cast<IBase*>(itf);
}

// The editable terrain is the editor's, which stays on the D3D9 renderer.
IBase* __fastcall createTerrainEditable(unsigned int, IBase*)
{
    notNative("dice.hfe.geom.TerrainEditable (the editor's terrain)");
}

// IBase.

void Terrain::addRef() { ++m_refCount; }
int Terrain::getRef() { return m_refCount; }

int Terrain::release()
{
    const int left = --m_refCount;
    if (left == 0)
        deletingDestructor(1);
    return left;
}

void* Terrain::queryInterface(unsigned int iid) const
{
    if (iid == 1u || iid == kTerrainIid)
        return const_cast<Terrain*>(this);
    return nullptr;
}

unsigned int Terrain::getReflectionTypeId() { return kTerrainClassId; }

// The cluster's primary heightmap and its size, which the ring's records follow; the render style
// resolves to the high style, the native terrain's only one.
void Terrain::init()
{
    ::dice::hfe::world::IHeightmapCluster* const cluster = heightmapCluster();
    m_primaryHeightmap = cluster ? cluster->getPrimaryHeightmap() : nullptr;
    if (m_primaryHeightmap)
        m_primaryHeightmap->getSize(m_heightmapSizeX, m_heightmapSizeZ);
    if (m_renderStyle == 2)
        m_renderStyle = 0;
}

void Terrain::load(const std::string& path)
{
    const int savedPriority = dx9rend::resourceManagerSwapDefaultPriority(10);
    ::dice::hfe::eventManager->postEvent(ECHud, 7u, const_cast<char*>("Loading Terrain.."), 0.0f);
    init();
    if (!m_primaryHeightmap)
        std::fprintf(stderr, "[rend-vk] terrain: no primary heightmap in the cluster; the ring's records are wrong\n");
    ::rendvk::retail::loadTerrainFile(*this, path);
    setupWater();
    ::dice::hfe::eventManager->postEvent(ECHud, 7u, const_cast<char*>("Loading Templates.."), 0.0f);
    dx9rend::resourceManagerSwapDefaultPriority(savedPriority);
    ::rendvk::retail::terrainLoaded(*this);
}

void Terrain::slot07_noop() {}
void Terrain::slot11_noop() {}
void Terrain::slot49_noop(int) {}

void Terrain::setRenderStyle(int style)
{
    if (style < 2 && style >= 0)
        m_renderStyle = style;
}
int Terrain::getRenderStyle() { return m_renderStyle; }

// The per-frame step: the native terrain has no culler to step; the water's settings go to the native
// water (updateWaterConstants).
void Terrain::update()
{
    updateWaterConstants();
}

int Terrain::getPatchCount() { return m_patchCount; }
int Terrain::getPatchSize() { return m_patchSize; }
const Vec3* Terrain::getPrimaryWorldScale() { return &m_primaryWorldScale; }
const Vec3* Terrain::getSecondaryWorldScale() { return &m_secondaryWorldScale; }
// The per-patch answers only retail's undergrowth load read; the Vulkan build's undergrowth
// (Adapter/Undergrowth.cpp, M5.6) reads none of them.
float Terrain::getPatchField9C(int) { notNative("Terrain::getPatchField9C (retail's undergrowth cells)"); }
float Terrain::getPatchField98(int) { notNative("Terrain::getPatchField98 (retail's undergrowth cells)"); }
void* Terrain::getPatchColormap(int) { notNative("Terrain::getPatchColormap (retail's undergrowth cells)"); }
void* Terrain::getPatchLightmap(int) { notNative("Terrain::getPatchLightmap (retail's undergrowth cells)"); }
bool Terrain::getPatchHasNoDetail(int) { notNative("Terrain::getPatchHasNoDetail (retail's undergrowth cells)"); }

void Terrain::setFarSideTiling(float x, float y)
{
    m_farSideTiling.x = x;
    m_farSideTiling.y = y;
}
Vec2* Terrain::getFarSideTiling(Vec2* out)
{
    *out = m_farSideTiling;
    return out;
}
void Terrain::setFarTopTilingHi(float v) { m_farTopTilingHi = v; }
float Terrain::getFarTopTilingHi() { return m_farTopTilingHi; }
void Terrain::setFarTopTilingLow(float v) { m_farTopTilingLow = v; }
float Terrain::getFarTopTilingLow() { return m_farTopTilingLow; }
void Terrain::setFarYOffset(float v) { m_farYOffset = v; }
float Terrain::getFarYOffset() { return m_farYOffset; }

// The sun colour is stored at a quarter and the GI colour at a half, clamped to [0, 1]; their
// console getters give them back times four and two.
void Terrain::setSunColor(float r, float g, float b)
{
    m_sunColor.x = r * 0.25f;
    m_sunColor.y = g * 0.25f;
    m_sunColor.z = b * 0.25f;
    clamp01(m_sunColor);
    m_lightingDirty = 1;
}
Vec3* Terrain::getSunColor(Vec3* out)
{
    out->x = m_sunColor.x * 4.0f;
    out->y = m_sunColor.y * 4.0f;
    out->z = m_sunColor.z * 4.0f;
    return out;
}
Vec3* Terrain::getSunColorRaw(Vec3* out)
{
    *out = m_sunColor;
    return out;
}
void Terrain::setGIColor(float r, float g, float b)
{
    m_giColor.x = r * 0.5f;
    m_giColor.y = g * 0.5f;
    m_giColor.z = b * 0.5f;
    clamp01(m_giColor);
    m_lightingDirty = 1;
}
Vec3* Terrain::getGIColorTimes2(Vec3* out)
{
    out->x = m_giColor.x + m_giColor.x;
    out->y = m_giColor.y + m_giColor.y;
    out->z = m_giColor.z + m_giColor.z;
    return out;
}
Vec3* Terrain::getGIColorRaw(Vec3* out)
{
    *out = m_giColor;
    return out;
}
Vec3* Terrain::getAmbientColor(Vec3* out) const
{
    *out = m_ambientColor;
    return out;
}
void Terrain::setAmbientColor(float r, float g, float b)
{
    m_ambientColor.x = r;
    m_ambientColor.y = g;
    m_ambientColor.z = b;
    m_lightingDirty = 1;
}
void Terrain::setGIColorHigh(const Vec3& colour) { m_giColorHigh = colour; }
void Terrain::setGIColorLow(const Vec3& colour) { m_giColorLow = colour; }

// The water's settings, kept for its port (M5) and the console.
Vec2* Terrain::getWaterScroll(Vec2* out)
{
    *out = m_waterScroll;
    return out;
}
void Terrain::setWaterScroll(float x, float y)
{
    m_waterScroll.x = x;
    m_waterScroll.y = y;
}
float Terrain::getWaterAnimSpeed() { return m_waterAnimSpeed; }
void Terrain::setWaterAnimSpeed(float v) { m_waterAnimSpeed = v; }
std::string Terrain::getWaterNormalMap() { return m_waterVolumeName; }
void Terrain::setWaterNormalMap(std::string name)
{
    m_waterVolumeName = name;
    setupWater();
}
Vec4* Terrain::getWaterSpecularColor(Vec4* out)
{
    const float* const v = material(*this).specularColor.value;
    out->x = v[0];
    out->y = v[1];
    out->z = v[2];
    out->w = v[3];
    return out;
}
void Terrain::setWaterSpecularColor(float r, float g, float b, float a)
{
    float* const v = material(*this).specularColor.value;
    v[0] = r;
    v[1] = g;
    v[2] = b;
    v[3] = a;
}
float Terrain::getWaterSpecularPower() { return material(*this).specularPower.value; }
void Terrain::setWaterSpecularPower(float v) { material(*this).specularPower.value = v; }
Vec3 Terrain::getWaterColor() const
{
    Vec3 c;
    c.x = m_waterRecord[0];
    c.y = m_waterRecord[1];
    c.z = m_waterRecord[2];
    return c;
}
void Terrain::setWaterColor(Vec3 colour)
{
    m_waterRecord[0] = colour.x;
    m_waterRecord[1] = colour.y;
    m_waterRecord[2] = colour.z;
}
float Terrain::getWaterTransparency() const { return m_waterRecord[3]; }
float Terrain::getWaterReflectivity() const { return m_waterRecord[4]; }
void Terrain::setWaterTransparency(float value) { m_waterRecord[3] = value; }
void Terrain::setWaterReflectivity(float value) { m_waterRecord[4] = value; }

// The water (M5.11) is the native water's (Water/Water.h): retail's techniques, normal map and
// textures are not loaded (setupWater), and the sea is drawn by the water pass, not here (drawWater).
void Terrain::setupWater() {}
void Terrain::drawWater() {}
// The settings Water.con left, converted when they change, and the sea at the cluster's sea-water
// level where retail draws its water (the +0xB8 arm's gate, m_flag35A).
void Terrain::updateWaterConstants()
{
    ::rendvk::retail::TerrainWater w;
    const Vec3 colour = getWaterColor();
    w.colour[0] = colour.x;
    w.colour[1] = colour.y;
    w.colour[2] = colour.z;
    w.scroll[0] = m_waterScroll.x;
    w.scroll[1] = m_waterScroll.y;
    w.animationSpeed = m_waterAnimSpeed;
    ::dice::hfe::world::IHeightmapCluster* const cluster = heightmapCluster();
    ::rendvk::retail::terrainWater(w, m_flag35A != 0 && cluster, cluster ? cluster->getSeaWaterLevel() : 0.0f);
}
// setupWater acquires nothing here, so there is nothing to release.
void Terrain::releaseWater() {}

// The world pass's first arm: the terrain, the ring included, drawn by the ground with the import's
// surfaces (the draw gate is the console's drawPrimaryLightmaps), then the water. Since M5.9 it also
// hands the particles the sun's visibility over the ground, the lightmap's green, for the next frame,
// and since M5.11 the water likewise.
void Terrain::renderWorldPassBegin()
{
    update();
    {
        const ::rendvk::retail::TerrainGround g = ::rendvk::retail::terrainGround();
        ::rendvk::particle::Shade shade;
        shade.texture = g.baked.texture;
        shade.channel = g.sunChannel;
        shade.originX = g.baked.originX;
        shade.originZ = g.baked.originZ;
        shade.spacingX = g.baked.spacingX;
        shade.spacingZ = g.baked.spacingZ;
        ::rendvk::particle::setShade(shade);
        // The water's too, for the surfaces without a baked shadow of their own (M5.11).
        ::rendvk::water::SunMap map;
        map.texture = g.baked.texture;
        map.channel = g.sunChannel;
        map.originX = g.baked.originX;
        map.originZ = g.baked.originZ;
        map.spacingX = g.baked.spacingX;
        map.spacingZ = g.baked.spacingZ;
        ::rendvk::water::setSunMap(map);
    }
    if (m_drawMain)
    {
        const ::rendvk::scene::CpuTimer timer("ground draw");
        if (::rendvk::gfx::CommandList* const cmd = ::rendvk::scene::commands())
        {
            ::rendvk::retail::terrainGroundSurfaces(*this);
            ::rendvk::ground::draw(*cmd, ::rendvk::scene::frame(), ::rendvk::scene::view().zoom);
        }
    }
    if (m_flag35A)
        drawWater();
}

// The closing arm drew retail's colour passes and its ring, which the ground draws in the first.
void Terrain::renderWorldPassEnd() {}

void Terrain::drawDepthComplexity(int) { notNative("Terrain::drawDepthComplexity"); }
void Terrain::drawTechniquePass(Frustum*, int, int) { notNative("Terrain::drawTechniquePass"); }
void Terrain::buildSurroundingGeometry() { notNative("Terrain::buildSurroundingGeometry"); }
void Terrain::buildLegacyBaseGridVertexTable() { notNative("Terrain::buildLegacyBaseGridVertexTable"); }

// The terrain quality: the import's reload of the detail textures and maps, after which the
// surface's layers and weights follow (Import/Terrain.h).
void Terrain::setLowQuality(unsigned char value)
{
    if (m_lowQuality != value)
    {
        m_lowQuality = value;
        m_lowQualityB = value;
        ::rendvk::retail::reloadTerrainQuality(*this);
    }
}

// The streaming scan preloads the patches' maps around the view; the native terrain keeps its maps
// resident, so there is nothing to preload.
void Terrain::geometryStreamTick(const Frustum*) {}

// The listeners: the object is not registered with either, so they are not called.
void Terrain::onDeviceLost() {}
void Terrain::onDeviceReset() { m_lightingDirty = 1; }
void Terrain::onDeviceDestroy() {}
void Terrain::onRenderPathActivated(int path) { m_renderPath = path; }
void Terrain::onRenderPathDeactivated() {}
void Terrain::onRenderPathChanged(int path) { m_renderPath = path; }
void Terrain::onRenderPathNotification(int) { ::renddx9abi::logf("[Terrain.cpp:3313] TBM: Dont use this!"); }
int Terrain::getCurrentRenderPath() const { return m_renderPath; }
std::string Terrain::getRenderPathListenerName() const { return std::string("Terrain"); }

// The terrain culler's console objects (`terrainCuller.*`): there is no culler. No vanilla level
// sets one of them.
bool registerTerrainCullerConsoleObjects() { return true; }
bool unregisterTerrainCullerConsoleObjects() { return true; }

// The video options' terrain quality sets the culler's LOD switch distance; the ground's ranges
// follow the view instead (Ground/Ground.h), so the value has nowhere to go. Logged once.
void RD9_THUNK setCullerLodSwitchDistance(TerrainCuller* RD9_THUNK_EDX, int value)
{
    static bool logged = false;
    if (logged)
        return;
    logged = true;
    std::fprintf(stderr,
                 "[rend-vk] terrain: the culler's LOD switch distance (%d) is not used; the ground's ranges follow "
                 "the view (logged once)\n",
                 value);
    std::fflush(stderr);
}

} // namespace geom
} // namespace hfe
} // namespace dice
