// rend-rewrite M3.10: the retail import of the terrain's surface; see Terrain.h. Built into the
// renderer image, where the terrain types live.
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/Geom/QuadPatch.h"
#include "../../BF2/RendDX9/Texture.h"

#include "Terrain.h"
#include "TerrainHeights.h"

#include "../Texture/Texture.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>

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

// Roughness by the detail texture's name (decision 11). Tuned by eye.
struct SurfaceClass
{
    const char* pattern;
    float roughness;
};
const SurfaceClass kClasses[] = {
    {"tarmac", 0.8f}, {"concrete", 0.8f}, {"cobble", 0.8f}, {"rock", 0.85f}, {"stone", 0.85f},
    {"snow", 0.6f},   {"mud", 0.8f},      {"sand", 0.9f},   {"beach", 0.9f}, {"gravel", 0.9f},
};
constexpr float kDefaultRoughness = 0.95f;  // grass, dirt, leaves, fields
constexpr float kWetRoughness = 0.35f;      // the environment-mapped layers

float roughnessOf(const dx9rend::EngineTexture* texture, bool wet)
{
    if (wet)
        return kWetRoughness;
    if (!texture)
        return kDefaultRoughness;
    std::string name(texture->name);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    for (const SurfaceClass& c : kClasses)
        if (name.find(c.pattern) != std::string::npos)
            return c.roughness;
    return kDefaultRoughness;
}

gfx::Texture gpu(void* texture)
{
    return texture::of(static_cast<const dx9rend::EngineTexture*>(texture));
}

// What an instance was built from; a change rebuilds it.
struct Key
{
    uint32_t images = 0;
    float fade[2] = {0.0f, 0.0f};
    bool operator==(const Key& o) const { return images == o.images && fade[0] == o.fade[0] && fade[1] == o.fade[1]; }
};

struct State
{
    const geom::Terrain* terrain = nullptr;
    TerrainMaterials materials;
    Key key;
};

State& state()
{
    static State s;
    return s;
}

// The culler's LOD 0 morph distances (Terrain::applyFrameConstants' near0 and far0). The culler's
// LOD distance is set by its first update, after the load: `culled` is false until then, and the
// layers are not faded.
Key keyOf(const geom::Terrain& t, bool culled)
{
    Key k;
    k.images = texture::images();
    const geom::TerrainCuller* const c = t.m_culler;
    if (culled && c)
    {
        const double lod = static_cast<double>(c->lodDistance);
        k.fade[0] = static_cast<float>(lod * c->lodFactor20);
        k.fade[1] = static_cast<float>(lod * c->lodFactor24);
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

mt::Desc patchDesc(const geom::Terrain& t, const Key& k)
{
    mt::Desc d;
    d.name = "terrain patches";
    const float patch = static_cast<float>(t.m_patchSize) * t.m_primaryWorldScale.x;  // a patch's width
    variations(t, d, patch, farTopTiling(t), t.m_farSideTiling.x);
    d.fadeStart = k.fade[0];
    d.fadeEnd = k.fade[1];
    d.farRoughness = kDefaultRoughness;
    d.triplanarThresholds[0] = 0.2f;
    d.triplanarThresholds[1] = 0.5f;
    d.triplanarThresholds[2] = 0.2f;

    const int count = std::min<int>(kRetailLayers, static_cast<int>(t.m_detailTextures.size()));
    d.layerCount = static_cast<uint32_t>(count);
    for (int i = 0; i < count; ++i)
    {
        const geom::TerrainDetailTexture* const r = t.m_detailTextures[i];
        mt::Layer& l = d.layers[i];
        l.weightMap = static_cast<uint8_t>(i / 3);
        l.weightChannel = static_cast<uint8_t>(2 - i % 3);
        if (!r)
            continue;
        l.colour = gpu(r->texture);
        l.normal = gpu(r->normalTexture);
        if (r->sideTexture != r->texture)
            l.sideColour = gpu(r->sideTexture);
        if (r->sideNormalTexture != r->normalTexture)
            l.sideNormal = gpu(r->sideNormalTexture);
        l.colourFactor[0] = l.colourFactor[1] = l.colourFactor[2] = kDetailFactor;
        l.roughness = roughnessOf(static_cast<const dx9rend::EngineTexture*>(r->texture), r->envMap != 0);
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
mt::Desc ringDesc(const geom::Terrain& t)
{
    mt::Desc d;
    d.name = "terrain ring";
    const double quarter = t.m_secondaryWorldScale.x * 0.25;
    const double patches = static_cast<double>(t.m_patchCount);
    const float width = static_cast<float>(t.m_patchSize) * t.m_secondaryWorldScale.x;
    variations(t, d, width, static_cast<float>(patches * farTopTiling(t) / quarter),
               static_cast<float>(patches * t.m_farSideTiling.x / quarter));
    d.variations[0].nearStrength = 1.0f;
    d.farRoughness = kDefaultRoughness;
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
    const mt::Desc patches = patchDesc(t, k);
    const mt::Desc ring = ringDesc(t);
    const bool made = s.materials.patches && s.materials.ring;
    if (made)
    {
        mt::update(s.materials.patches, patches);
        mt::update(s.materials.ring, ring);
        static unsigned logged = 0;
        if ((k.fade[0] != s.key.fade[0] || k.fade[1] != s.key.fade[1]) && ++logged <= 8)
        {
            std::fprintf(stderr, "[rend-vk] import: terrain surface: the layers fade from %.0f to %.0f m%s\n", k.fade[0],
                         k.fade[1], logged == 8 ? " (further changes are not logged)" : "");
            std::fflush(stderr);
        }
    }
    else
    {
        material::destroy(s.materials.patches);
        material::destroy(s.materials.ring);
        s.materials.patches = mt::create(patches);
        s.materials.ring = mt::create(ring);
        std::fprintf(stderr,
                     "[rend-vk] import: terrain surface: %u layers; the patches' and the ring's instances%s\n",
                     patches.layerCount, s.materials.patches && s.materials.ring ? "" : " FAILED");
        std::fflush(stderr);
    }
    s.terrain = &t;
    s.key = k;
}

} // namespace

void terrainLoaded(const geom::Terrain& t)
{
    build(t, keyOf(t, false));
    terrainHeightsLoaded();  // M4.2: the heights, from the cluster
}

TerrainMaterials terrainMaterials(const geom::Terrain& t)
{
    State& s = state();
    const Key k = keyOf(t, true);
    if (s.terrain != &t || !(k == s.key))
        build(t, k);
    return s.materials;
}

mt::Tile terrainTile(const geom::Terrain& t, const geom::QuadPatch& patch)
{
    mt::Tile tile;
    tile.colour = gpu(patch.colormap);
    tile.weights[0] = gpu(patch.detailMap[0]);
    tile.weights[1] = gpu(patch.detailMap[1]);
    tile.strength = gpu(patch.lowDetailmap);
    // The layers drawFinal draws on the patch: none at low terrain quality, not the debug-hidden
    // one, only those with a detail texture.
    tile.layerMask = 0;
    if (!t.m_lowQualityB)
        for (int layer = 0; layer < kRetailLayers && layer < static_cast<int>(patch.detailLayers.size()); ++layer)
            if (patch.detailLayers[layer] && layer != t.m_hiddenDetailLayer &&
                layer < static_cast<int>(t.m_detailTextures.size()) && t.m_detailTextures[layer])
                tile.layerMask |= 1u << layer;
    return tile;
}

mt::Tile terrainRingTile(const geom::SurroundingPatch& patch)
{
    mt::Tile tile;
    tile.colour = gpu(patch.colormap);
    tile.strength = gpu(patch.lowDetailmap);
    tile.layerMask = 0;
    return tile;
}

void terrainRelease(const geom::Terrain& t)
{
    State& s = state();
    if (s.terrain != &t)
        return;
    terrainHeightsRelease();
    material::destroy(s.materials.patches);
    material::destroy(s.materials.ring);
    s = State();
}

} // namespace retail
} // namespace rendvk
