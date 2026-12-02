// rend-rewrite M3.10: the retail import of the terrain's surface; see Terrain.h. Built into the
// renderer image, where the terrain types live.
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/Geom/XpLightManager.h"
#include "../../BF2/RendDX9/Texture.h"

#include "Terrain.h"
#include "TerrainHeights.h"
#include "TerrainMaps.h"

#include "../Ground/Ground.h"
#include "../Particle/Particle.h"
#include "../Scene/Scene.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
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
namespace dx9rend = ::dice::hfe::dx9rend;
namespace mt = ::rendvk::material::terrain;

// Retail's detail layers: two detail maps of three channels. Layer 6 is the water's underwater pass.
constexpr int kRetailLayers = 6;

// Retail multiplies a detail texel by 2 in gamma space; in linear space that is 2 ^ 2.2.
constexpr float kDetailFactor = 4.5948f;
// Retail multiplies its terms in gamma space: a term's contrast in linear space.
constexpr float kGamma = 2.2f;
// TerrainShader_Hi.fx's vTexScale.y: the side planes' v per unit of height.
constexpr float kSideV = -0.0061514801f;

// Roughness and specular occlusion by the detail texture's name (decision 11 as amended). Retail's
// terrain has no gloss and no sun highlight (TerrainShader_Hi.fx lights it diffusely, the
// environment-mapped layers aside); the specular occlusion is how much of its reflection a surface's
// small-scale geometry hides: most for grass and other vegetation, least for smooth surfaces.
// Kept low on dry ground, whose sun lobe at a grazing view towards the sun otherwise washes it out to
// a flat sheen (2026-12-02). Tuned by eye.
struct SurfaceClass
{
    const char* pattern;
    float roughness;
    float specularOcclusion;
};
const SurfaceClass kClasses[] = {
    {"tarmac", 0.8f, 0.2f},  {"concrete", 0.8f, 0.2f}, {"cobble", 0.8f, 0.2f}, {"rock", 0.85f, 0.2f},
    {"stone", 0.85f, 0.2f},  {"snow", 0.6f, 0.5f},     {"mud", 0.8f, 0.3f},    {"sand", 0.9f, 0.15f},
    {"beach", 0.9f, 0.15f},  {"gravel", 0.9f, 0.15f},
};
const SurfaceClass kDefaultClass = {"", 0.95f, 0.1f};  // grass, dirt, leaves, fields
// The environment-mapped layers keep their puddles in the colour's alpha: retail mixes the
// environment map in by it (TerrainShader_Hi.fx, FullDetailWithEnvMap), up to about a half in the
// shipped textures. [CHOSEN] twice the alpha is the native puddles' share, so those are full puddles.
constexpr float kPuddles = 2.0f;
constexpr float kDefaultRoughness = 0.95f;             // kDefaultClass's, also the far terrain's
constexpr float kDefaultSpecularOcclusion = 0.1f;

const SurfaceClass& surfaceClass(const dx9rend::EngineTexture* texture)
{
    if (!texture)
        return kDefaultClass;
    std::string name(texture->name);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    for (const SurfaceClass& c : kClasses)
        if (name.find(c.pattern) != std::string::npos)
            return c;
    return kDefaultClass;
}

gfx::Texture gpu(void* texture)
{
    return texture::of(static_cast<const dx9rend::EngineTexture*>(texture));
}

// What an instance was built from; a change rebuilds it.
struct Key
{
    uint32_t images = 0;
    bool lowQuality = false;
    int hiddenLayer = -1;
    // The baked point light's colour (M6.7): the light manager's single-point colour, as the statics'.
    float pointColour[3] = {0.0f, 0.0f, 0.0f};
    bool operator==(const Key& o) const
    {
        return images == o.images && lowQuality == o.lowQuality && hiddenLayer == o.hiddenLayer &&
               pointColour[0] == o.pointColour[0] && pointColour[1] == o.pointColour[1] &&
               pointColour[2] == o.pointColour[2];
    }
};

struct State
{
    const geom::Terrain* terrain = nullptr;
    TerrainMaterials materials;
    TerrainMaps maps;
    Key key;
    bool built = false;  // the maps and instances made for `terrain`
};

State& state()
{
    static State s;
    return s;
}

Key keyOf(const geom::Terrain& t)
{
    Key k;
    k.images = texture::images();
    k.lowQuality = t.m_lowQualityB != 0;
    k.hiddenLayer = t.m_hiddenDetailLayer;
    if (geom::g_LightManager)
    {
        const ::dice::hfe::Vec3 point = geom::g_LightManager->getSinglePointColor();
        k.pointColour[0] = point.x;
        k.pointColour[1] = point.y;
        k.pointColour[2] = point.z;
    }
    return k;
}

// The low-detail texture's two terms, for a tile `tileSize` world units across and the side
// planes' u tiling `sideU` per tile.
void variations(const geom::Terrain& t, mt::Desc& d, float tileSize, float topTiling, float sideU)
{
    const gfx::Texture lowDetail = gpu(t.m_lowDetailTexture);
    mt::Variation& top = d.variations[0];
    top.texture = lowDetail;
    top.mapping.projection = mt::Projection::top;
    top.mapping.topScale = topTiling / tileSize;
    top.topChannel = 2;
    top.strengthChannel = 0;
    top.nearStrength = 0.5f;
    top.contrast = kGamma;

    mt::Variation& mountain = d.variations[1];
    mountain.texture = lowDetail;
    mountain.mapping.projection = mt::Projection::triplanar;
    mountain.mapping.topScale = topTiling / tileSize;
    mountain.mapping.sideScale[0] = sideU / tileSize;
    mountain.mapping.sideScale[1] = kSideV * t.m_farSideTiling.y;
    mountain.mapping.sideOffset = t.m_farYOffset;
    mountain.topChannel = 0;
    mountain.sideChannel = 1;
    mountain.strengthChannel = 2;
    mountain.contrast = kGamma;
}

float farTopTiling(const geom::Terrain& t)
{
    return t.m_lowQualityB == 0 ? t.m_farTopTilingHi : t.m_farTopTilingLow;
}

mt::Desc patchDesc(const geom::Terrain& t, const Key& k, const TerrainMaps& maps)
{
    mt::Desc d;
    d.name = "terrain patches";
    d.macro = maps.colour;
    d.weights = maps.weights;
    d.weightSlices = maps.weightSlices;
    d.strength = maps.strength;
    d.baked = maps.lightmap;
    d.shadowChannel = 1;     // green: the sun's visibility
    d.occlusionChannel = 2;  // blue: the sky's
    // Red: the baked point lights (M6.7), times the light manager's single-point colour as the
    // statics' lightmaps are (Mesh/StaticMeshScene.cpp); the local lights take over near the camera.
    // [CHOSEN] the statics' conversion: retail's terrain shader scales its point colour by constants of
    // its own, not read here.
    d.lightChannel = 0;
    for (int i = 0; i < 3; ++i)
        d.light[i] = k.pointColour[i] * scene::retailLux();
    const float patch = static_cast<float>(t.m_patchSize) * t.m_primaryWorldScale.x;  // a patch's width
    // The fade is left to the native default (decision 10): retail's follows its culler's level of
    // detail, which the native terrain does not have.
    variations(t, d, patch, farTopTiling(t), t.m_farSideTiling.x);
    d.farRoughness = kDefaultRoughness;
    d.farSpecularOcclusion = kDefaultSpecularOcclusion;
    d.triplanarThresholds[0] = 0.2f;
    d.triplanarThresholds[1] = 0.5f;
    d.triplanarThresholds[2] = 0.2f;

    // At low terrain quality retail draws no layers.
    const int count = k.lowQuality ? 0 : std::min<int>(kRetailLayers, static_cast<int>(t.m_detailTextures.size()));
    d.layerCount = static_cast<uint32_t>(count);
    for (int i = 0; i < count; ++i)
    {
        const geom::TerrainDetailTexture* const r = t.m_detailTextures[i];
        mt::Layer& l = d.layers[i];
        // The stitched weights' layout (TerrainMaps.h); the debug-hidden layer reads no slice.
        l.weightSlice = static_cast<uint8_t>(i == k.hiddenLayer ? material::gpu::kTerrainWeightSlices : i / 3);
        l.weightChannel = static_cast<uint8_t>(i % 3);
        // Retail's layers fade into the macro colour.
        l.farColourFromMean = false;
        l.farRoughness = kDefaultRoughness;
        l.farSpecularOcclusion = kDefaultSpecularOcclusion;
        if (!r)
            continue;
        l.colour = gpu(r->texture);
        l.normal = gpu(r->normalTexture);
        if (r->sideTexture != r->texture)
            l.sideColour = gpu(r->sideTexture);
        if (r->sideNormalTexture != r->normalTexture)
            l.sideNormal = gpu(r->sideNormalTexture);
        l.colourFactor[0] = l.colourFactor[1] = l.colourFactor[2] = kDetailFactor;
        const SurfaceClass& c = surfaceClass(static_cast<const dx9rend::EngineTexture*>(r->texture));
        l.roughness = c.roughness;
        l.specularOcclusion = c.specularOcclusion;
        l.puddles = r->envMap != 0 ? kPuddles : 0.0f;
        l.mapping.projection = r->planeMap ? mt::Projection::triplanar : mt::Projection::top;
        l.mapping.topScale = r->topTiling / patch;
        l.mapping.sideScale[0] = r->sideTiling.x / patch;
        l.mapping.sideScale[1] = kSideV * r->sideTiling.y;
        l.mapping.sideOffset = r->yOffset;
    }
    return d;
}

// The ring's terms tile by its own constants (stfartextiling: the patch count over a quarter of the
// secondary scale), over a ring patch's grid width.
mt::Desc ringDesc(const geom::Terrain& t, const TerrainMaps& maps)
{
    mt::Desc d;
    d.name = "terrain ring";
    d.macro = maps.ringColour;
    d.strength = maps.ringStrength;
    const double quarter = t.m_secondaryWorldScale.x * 0.25;
    const double patches = static_cast<double>(t.m_patchCount);
    const float width = static_cast<float>(t.m_patchSize) * t.m_secondaryWorldScale.x;
    variations(t, d, width, static_cast<float>(patches * farTopTiling(t) / quarter),
               static_cast<float>(patches * t.m_farSideTiling.x / quarter));
    d.variations[0].nearStrength = 1.0f;
    d.farRoughness = kDefaultRoughness;
    d.farSpecularOcclusion = kDefaultSpecularOcclusion;
    d.triplanarThresholds[0] = 0.2f;
    d.triplanarThresholds[1] = 0.5f;
    d.triplanarThresholds[2] = 0.2f;
    return d;
}

void build(const geom::Terrain& t, const Key& k)
{
    State& s = state();
    if (s.terrain && s.terrain != &t)
        terrainRelease(*s.terrain);
    const std::vector<uint64_t> sources = s.maps.sources.empty() || k.images != s.key.images
                                              ? terrainMapSources(t)
                                              : s.maps.sources;
    // The weights are stitched only with layers, so a change of the terrain quality stitches again.
    const bool quality = s.built && k.lowQuality != s.key.lowQuality;
    if (s.maps.sources.empty() || sources != s.maps.sources || quality)
    {
        if (quality)
            std::fprintf(stderr, "[rend-vk] import: terrain maps: the terrain quality changed; stitched again\n");
        else if (!s.maps.sources.empty())
        {
            size_t changed = 0;
            for (size_t i = 0; i < sources.size(); ++i)
                changed += i >= s.maps.sources.size() || sources[i] != s.maps.sources[i];
            std::fprintf(stderr, "[rend-vk] import: terrain maps: %zu of %zu sources have new images; stitched again\n",
                         changed, sources.size());
        }
        // The maps' sources are new or got new images: stitch them again, after the instances that
        // name the old ones.
        material::destroy(s.materials.patches);
        material::destroy(s.materials.ring);
        s.materials = TerrainMaterials();
        stitchTerrainMaps(t, s.maps);
    }
    const mt::Desc patches = patchDesc(t, k, s.maps);
    const mt::Desc ring = ringDesc(t, s.maps);
    const bool made = s.materials.patches && s.materials.ring;
    if (made)
    {
        mt::update(s.materials.patches, patches);
        mt::update(s.materials.ring, ring);
    }
    else
    {
        material::destroy(s.materials.patches);
        material::destroy(s.materials.ring);
        s.materials.patches = mt::create(patches);
        s.materials.ring = mt::create(ring);
        std::fprintf(stderr,
                     "[rend-vk] import: terrain surface: %u layers fading from %.0f to %.0f m; the patches' and the "
                     "ring's instances%s\n",
                     patches.layerCount, patches.fadeStart, patches.fadeEnd,
                     s.materials.patches && s.materials.ring ? "" : " FAILED");
        std::fflush(stderr);
    }
    s.terrain = &t;
    s.key = k;
    s.built = true;
}

} // namespace

void terrainLoaded(const geom::Terrain& t)
{
    // The maps and instances are made when the terrain first draws (terrainMaterials): most of the
    // patches' maps get new images in place between the load and the first frame (238 of 326 on
    // Dalian Plant), which would stitch them twice.
    State& s = state();
    if (s.terrain && s.terrain != &t)
        terrainRelease(*s.terrain);
    s.terrain = &t;
    terrainHeightsLoaded();  // M4.2: the heights, from the cluster
}

TerrainMaterials terrainMaterials(const geom::Terrain& t)
{
    State& s = state();
    const Key k = keyOf(t);
    if (s.terrain != &t || !(k == s.key) || !s.built)
        build(t, k);
    return s.materials;
}

void terrainGroundSurfaces(const geom::Terrain& t)
{
    const TerrainMaterials m = terrainMaterials(t);
    ground::setSurface(kPrimaryRegion, m.patches);
    ground::setSurface(kRingRegion, m.ring);
}

TerrainGround terrainGround()
{
    const State& s = state();
    TerrainGround g;
    g.colourScale = kDetailFactor;
    if (s.built)
    {
        g.colour = s.maps.colour;
        g.baked = s.maps.lightmap;
    }
    return g;
}

void terrainRelease(const geom::Terrain& t)
{
    State& s = state();
    if (s.terrain != &t)
        return;
    terrainHeightsRelease();
    particle::setShade(particle::Shade());  // its lightmap goes below (M5.9)
    ground::releaseTree();
    ground::setSurface(kPrimaryRegion, material::Instance());
    ground::setSurface(kRingRegion, material::Instance());
    material::destroy(s.materials.patches);
    material::destroy(s.materials.ring);
    releaseTerrainMaps(s.maps);
    s = State();
}

} // namespace retail
} // namespace rendvk
