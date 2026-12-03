// rend-rewrite M3.10, M4.3: the terrain surface, the native shading model for heightfield terrain.
//
// It takes a world position and a normal, so any terrain geometry can draw it. Its inputs are the
// block (Desc): its layers, its variation terms, the distances the layers fade over, and its maps,
// textures over the world's x and z sampled by world position (Map: each with its own origin and
// texel spacing): a macro colour, the layers' weights, the variation terms' strengths, and baked
// shadow and occlusion. Every map is optional. Its blocks are gpu::TerrainSurface and
// gpu::TerrainLayer (Material/Blocks.h); Shaders/terrainsurface.slang evaluates them into the
// lighting's inputs (Shaders/material.slang, SurfaceInputs) and a shadow input:
//
// - plane weights: b = max(|normal| - triplanarThresholds, 0), w = b / (b.x + b.y + b.z), the top
//   plane alone where the sum is 0. A projected texture reads (x, z) * topScale on the top plane
//   and, for the triplanar projection, (z, y) and (x, y) on the planes facing x and z, scaled by
//   sideScale and offset along y by sideOffset, blended by w;
// - layer i's weight is its channel of its slice of the weights (0 without the map); the weights
//   are meant to sum to 1, and their remainder, r = max(1 - sum, 0), is neutral: colour 1, the far
//   roughness, the geometry's normal;
// - the fade, f = clamp((view distance - fadeStart) / (fadeEnd - fadeStart), 0, 1), takes each
//   layer towards its far values: colour_i = mix(colourFactor * colour texture, farColour, f),
//   roughness_i = mix(roughness, farRoughness_i, f), specular occlusion_i likewise; detail colour =
//   sum(weight * colour_i) + r, detail roughness and specular occlusion likewise (the far values
//   for the remainder); the far colour is by default the colour texture's mean (its last mip)
//   times the factor, the far roughness and specular occlusion the layer's own;
// - normal = normalize(mix(normalize(sum(weight * layer normal) + r * normal), normal, f)), each
//   layer's normal map read in its planes' frames, the side normal map on the side planes;
// - puddles: a layer with `puddles` above 0 holds still water where its colour texture's alpha is
//   high, a share p = clamp(alpha * puddles, 0, 1) * (1 - f) of it: its colour times
//   mix(1, kPuddleDarkening, p), its roughness mix(roughness_i, kPuddleRoughness, p), its specular
//   occlusion mix(occlusion_i, 1, p) and its normal mix(layer normal, normal, p), before the weights
//   sum them (Shaders/terrainsurface.slang holds the two constants);
// - base colour = macro colour * detail colour * the variation terms. A term with a texture is
//   max(mix(1, 2 * v, s), 0) ^ contrast, where v is its texture's channel (the top plane's channel
//   on the top plane, the side channel on the side planes) and s its channel of the strength map
//   (1 where the map is absent) times mix(nearStrength, 1, f): a mid-grey texel leaves the colour
//   as it is;
// - occlusion and shadow are their channels of the baked map (1 without it or the channel);
//   metalness 0, opaque.
//
// The view distance is the geometry's to give: the ground's draw gives the distance over the view's
// magnification, so a zoomed view keeps the layers on what it magnifies. The fade's distances are
// the content's, or by default the native quality's (kDefaultFadeStart and kDefaultFadeEnd);
// BF2_REND_VK_TERRAIN_FADE=start,end replaces the defaults, for tuning (M4.5).
//
// Colour textures (layer colours and the macro colour) are sampled through their sRGB views, as the
// standard surface's are; weight, strength, variation, baked and normal maps are linear. Layers and
// variations share a wrapping sampler, the maps a clamping one.
//
// A native model (README, Rules). Its pipelines belong to the geometry that draws it: the terrain
// geometry supplies the points (the ground, Shaders/grounddraw.slang), so the model registers no pass
// entries.
// Design: docs/subsystems/renderer/ (M3.10, M4.3).
#ifndef RENDVK_MATERIAL_TERRAIN_SURFACE_H
#define RENDVK_MATERIAL_TERRAIN_SURFACE_H

#include "Blocks.h"
#include "Material.h"

namespace rendvk {
namespace material {
namespace terrain {

constexpr int kLayers = static_cast<int>(gpu::kTerrainLayers);
constexpr int kVariations = static_cast<int>(gpu::kTerrainVariations);

enum class Projection : uint8_t
{
    top,        // the top plane only
    triplanar,  // three planes, weighted by the normal
};

// Where a projected texture lies, in world units.
struct Mapping
{
    Projection projection = Projection::top;
    float topScale = 1.0f;                   // repeats per unit on the top plane
    float sideScale[2] = {1.0f, 1.0f};       // along the side planes' u (horizontal) and v (y)
    float sideOffset = 0.0f;                 // added along v
};

struct Layer
{
    gfx::Texture colour;
    gfx::Texture normal;
    gfx::Texture sideColour;  // null: the colour texture on the side planes too
    gfx::Texture sideNormal;  // null: the normal map on the side planes too
    float colourFactor[3] = {1.0f, 1.0f, 1.0f};  // linear RGB
    float roughness = 1.0f;
    float specularOcclusion = 1.0f;  // 0..1, 1 for none (SurfaceInputs.specularOcclusion)
    float normalScale = 1.0f;
    float puddles = 0.0f;  // the colour texture's alpha times this is the puddles' share (0: none)
    Mapping mapping;
    uint8_t weightSlice = 0;    // the weights' array slice
    uint8_t weightChannel = 0;  // red, green, blue or alpha: 0 to 3
    // What the layer fades to: by default the colour texture's mean times the factor (white
    // without a texture) and the layer's roughness.
    bool farColourFromMean = true;
    float farColour[3] = {1.0f, 1.0f, 1.0f};  // linear RGB, when not from the mean
    float farRoughness = -1.0f;               // below 0: the layer's roughness
    float farSpecularOcclusion = -1.0f;       // below 0: the layer's specular occlusion
};

struct Variation
{
    gfx::Texture texture;  // null: the term is 1
    Mapping mapping;
    uint8_t topChannel = 0;
    uint8_t sideChannel = 0;
    uint8_t strengthChannel = 0;  // of the strength map
    float nearStrength = 1.0f;
    float contrast = 1.0f;
};

// A texture over the world's x and z: texel (i, j) is centred at world x = originX + i * spacingX,
// z = originZ + j * spacingZ (rows along z), clamped at its edges.
struct Map
{
    gfx::Texture texture;  // null: absent
    float originX = 0.0f;
    float originZ = 0.0f;
    float spacingX = 1.0f;  // world units per texel, above 0
    float spacingZ = 1.0f;
};

// Which channel of the baked map holds what; kNoChannel reads 1.
constexpr uint8_t kNoChannel = 0xFF;

// The layers' fade where the content sets none: the native quality's, in metres of unmagnified view
// distance. Chosen to keep M3.10's look, whose fade followed retail's culler (35 to 79 m on every
// vanilla level, unzoomed).
constexpr float kDefaultFadeStart = 35.0f;
constexpr float kDefaultFadeEnd = 80.0f;

struct Desc
{
    const char* name = nullptr;  // for logs; may be null

    Layer layers[kLayers];
    uint32_t layerCount = 0;
    Variation variations[kVariations];

    float fadeStart = kDefaultFadeStart;  // view distances
    float fadeEnd = kDefaultFadeEnd;      // at or below fadeStart: the layers end at fadeStart
    float farRoughness = 1.0f;
    float farSpecularOcclusion = 1.0f;  // where no layer is drawn
    float triplanarThresholds[3] = {0.0f, 0.0f, 0.0f};

    Map macro;     // the macro colour (sampled through its sRGB view); absent: white
    Map weights;   // a 2D array (gfx::TextureDesc::array) of the layers' weights; absent: 0
    uint32_t weightSlices = 0;
    Map strength;  // the variation terms' strengths, a term per channel; absent: 1
    Map baked;     // baked shadow, occlusion and light
    uint8_t shadowChannel = kNoChannel;
    uint8_t occlusionChannel = kNoChannel;
    // Baked diffuse light (M6.7): `light` (illuminance in lux, linear RGB) times this channel; none
    // for kNoChannel.
    uint8_t lightChannel = kNoChannel;
    float light[3] = {0.0f, 0.0f, 0.0f};

    gfx::SamplerDesc layerSampler = wrapSampler();
    gfx::SamplerDesc mapSampler = clampSampler();

    // The layers' sampler takes the detail bias (M6.4); the whole-terrain maps' does not.
    static gfx::SamplerDesc wrapSampler()
    {
        gfx::SamplerDesc s;
        s.maxAnisotropy = 8;
        s.detailBias = true;
        return s;
    }
    static gfx::SamplerDesc clampSampler()
    {
        gfx::SamplerDesc s;
        s.addressU = s.addressV = s.addressW = gfx::AddressMode::clamp;
        return s;
    }
};

// The instance's block: the surface, then every layer slot.
struct Block
{
    gpu::TerrainSurface surface;
    gpu::TerrainLayer layers[gpu::kTerrainLayers];
};
static_assert(sizeof(Block) == gpu::kTerrainBlockRows * gpu::kRowBytes, "the terrain block's rows");

// The model's id; registers it on the first call.
ModelId model();

// The block of `desc`, with its textures' table indices. Needs the graphics device for the
// indices and samplers: without one every texture is absent.
Block block(const Desc& desc);

// Creates an instance of the terrain surface (Material.h, create): opaque, one-sided.
Instance create(const Desc& desc);

// Replaces an instance's block with that of `desc`.
bool update(Instance instance, const Desc& desc);

} // namespace terrain
} // namespace material
} // namespace rendvk

#endif // RENDVK_MATERIAL_TERRAIN_SURFACE_H
