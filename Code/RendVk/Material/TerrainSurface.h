// rend-rewrite M3.10: the terrain surface, the native shading model for heightfield terrain.
//
// It takes a world position, a normal and the texture coordinates of the terrain tile the point
// lies in (0 to 1 across the tile), so any terrain geometry can draw it. A terrain is drawn in
// tiles; each tile has its own maps (Tile): a macro colour, two weight maps and a strength map,
// which cover the tile with their edge texels centred on its edges, so neighbouring tiles that
// share their edge texels meet without a seam. The block (Desc) holds what the whole terrain
// shares: its layers, its variation terms and the distances the layers fade over. Its blocks are
// gpu::TerrainSurface and gpu::TerrainLayer (Material/Blocks.h); Shaders/terrainsurface.slang
// evaluates them into the lighting's inputs (Shaders/material.slang, SurfaceInputs):
//
// - plane weights: b = max(|normal| - triplanarThresholds, 0), w = b / (b.x + b.y + b.z), the top
//   plane alone where the sum is 0. A projected texture reads (x, z) * topScale on the top plane
//   and, for the triplanar projection, (z, y) and (x, y) on the planes facing x and z, scaled by
//   sideScale and offset along y by sideOffset, blended by w;
// - layer i's weight is its channel of its weight map, 0 where the tile's mask leaves it out or the
//   map is absent; the weights' remainder, r = max(1 - sum, 0), is neutral: colour 1, the far
//   roughness, the geometry's normal;
// - detail colour = sum(weight * colourFactor * colour texture) + r; detail roughness and normal
//   likewise (each layer's normal map in its planes' frames, the side normal map on the side
//   planes);
// - the fade, f = clamp((view distance - fadeStart) / (fadeEnd - fadeStart), 0, 1), takes the
//   detail towards neutral: colour 1, the far roughness, the geometry's normal;
// - base colour = macro colour * mix(detail colour, 1, f) * the variation terms. A term with a
//   texture is max(mix(1, 2 * v, s), 0) ^ contrast, where v is its texture's channel (the top
//   plane's channel on the top plane, the side channel on the side planes) and s its channel of
//   the strength map (1 where the map is absent) times mix(nearStrength, 1, f): a mid-grey texel
//   leaves the colour as it is;
// - metalness 0, occlusion 1, opaque. Occlusion and shadow are the drawing pass's own inputs, as
//   baked light is for meshes.
//
// Colour textures (layer colours and the macro colour) are sampled through their sRGB views, as the
// standard surface's are; weight, strength, variation and normal maps are linear. Layers and
// variations share a wrapping sampler, the tile maps a clamping one.
//
// A native model (README, Rules). Its pipelines belong to the geometry that draws it: the terrain
// geometry supplies the points (Shaders/terrain.slang), so the model registers no pass entries.
// Design: docs/rend-rewrite/ (M3.10).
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
    float normalScale = 1.0f;
    Mapping mapping;
    uint8_t weightMap = 0;      // the tile's weight map, 0 or 1
    uint8_t weightChannel = 0;  // red, green, blue or alpha: 0 to 3
};

struct Variation
{
    gfx::Texture texture;  // null: the term is 1
    Mapping mapping;
    uint8_t topChannel = 0;
    uint8_t sideChannel = 0;
    uint8_t strengthChannel = 0;  // of the tile's strength map
    float nearStrength = 1.0f;
    float contrast = 1.0f;
};

struct Desc
{
    const char* name = nullptr;  // for logs; may be null

    Layer layers[kLayers];
    uint32_t layerCount = 0;
    Variation variations[kVariations];

    float fadeStart = 0.0f;  // view distances
    float fadeEnd = 0.0f;    // at or below fadeStart: the layers end at fadeStart
    float farRoughness = 1.0f;
    float triplanarThresholds[3] = {0.0f, 0.0f, 0.0f};

    gfx::SamplerDesc layerSampler = wrapSampler();
    gfx::SamplerDesc tileSampler = clampSampler();

    static gfx::SamplerDesc wrapSampler()
    {
        gfx::SamplerDesc s;
        s.maxAnisotropy = 8;
        return s;
    }
    static gfx::SamplerDesc clampSampler()
    {
        gfx::SamplerDesc s;
        s.addressU = s.addressV = s.addressW = gfx::AddressMode::clamp;
        return s;
    }
};

// One tile's maps.
struct Tile
{
    gfx::Texture colour;      // the macro colour; null: white
    gfx::Texture weights[2];  // the layers' weights, a layer per channel
    gfx::Texture strength;    // the variation terms' strengths, a term per channel; null: 1
    uint32_t layerMask = ~0u; // bit i: layer i may be drawn on this tile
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

// The tile record of `tile`, which the drawing pass hands the shader with each draw. `name` names
// the tile in logs.
gpu::TerrainTile tile(const Tile& tile, const char* name);

// Creates an instance of the terrain surface (Material.h, create): opaque, one-sided.
Instance create(const Desc& desc);

// Replaces an instance's block with that of `desc`.
bool update(Instance instance, const Desc& desc);

} // namespace terrain
} // namespace material
} // namespace rendvk

#endif // RENDVK_MATERIAL_TERRAIN_SURFACE_H
