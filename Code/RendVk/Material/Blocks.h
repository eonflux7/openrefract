// rend-rewrite M3.3: the parameter blocks of the native shading models, written once for C++ and
// Slang.
//
// C++ includes this header (Material/Material.h, Standard.h); Shaders/material.slang includes it
// into its module, so every shader that imports `material` sees the same declarations. Only the
// subset both languages read alike may appear here: structs whose fields are float4, uint4 or int4
// (each a 16-byte row, so the layout is the same under every buffer layout rule), and integer
// constants. A block's rows are addressed in the material buffer by its row index
// (Material.h, address).
//
// Native blocks only (README, Rules). Design: docs/subsystems/renderer/ (M3.3).
#ifndef RENDVK_MATERIAL_BLOCKS_H
#define RENDVK_MATERIAL_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace material {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::int4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// Bytes per row of the material buffer.
RVK_PUBLIC static const uint kRowBytes = 16;

// Alpha modes (Material.h, AlphaMode).
RVK_PUBLIC static const uint kAlphaOpaque = 0;   // alpha is 1
RVK_PUBLIC static const uint kAlphaCutout = 1;   // pixels below the cutoff are discarded, the rest opaque
RVK_PUBLIC static const uint kAlphaBlended = 2;  // blended over the scene by alpha, premultiplied

// The standard surface (Material/Standard.h): base colour, normal, roughness and metalness,
// occlusion, an optional detail map and an alpha mode. A texture index is a bindless 2D texture
// (Shaders/bindless.slang); 0 means the texture is absent and its neutral value is used: white
// colour, the flat normal, occlusion 1, roughness 1, metalness 1 (so the factors alone apply).
//
// Colour factors are linear. Colour textures are read through their sRGB views. Normal maps are
// tangent-space, x and y in the red and green channels (0..1 for -1..1), z rebuilt; +x points along
// increasing u and +y along increasing v. The ORM texture holds occlusion, roughness and metalness
// in red, green and blue.
RVK_PUBLIC struct StandardSurface
{
    RVK_PUBLIC float4 baseColour;   // linear RGB and alpha, times the base colour texture
    // rgb: linear, times the detail colour texture; w: the specular occlusion at mask 0
    // (kStandardMask*)
    RVK_PUBLIC float4 detailColour;
    // x, y: the roughness at ORM green 0 and 1, or at mask 0 and 1 with a mask (kStandardMask*);
    // z: metalness, times ORM blue; w: occlusion strength (0 ignores the ORM red channel, 1 applies
    // it fully)
    RVK_PUBLIC float4 surface;
    // x: base normal scale, y: detail normal scale (each scales the map's x and y), z: alpha cutoff
    // (kAlphaCutout), w: the specular occlusion (SurfaceInputs.specularOcclusion), at mask 1 with a
    // mask
    RVK_PUBLIC float4 scales;
    RVK_PUBLIC float4 uvTransform;       // the main texture coordinates: uv * xy + zw
    RVK_PUBLIC float4 detailUvTransform; // the detail texture coordinates: uv * xy + zw
    // x: base colour, y: normal map, z: ORM, w: detail colour
    RVK_PUBLIC uint4 textures;
    // x: detail normal map; y: sampler (bindless table index); z: texture coordinate sets, the main
    // one in bits 0-7, the detail one in bits 8-15 and the main one's animation set in bits 16-23
    // (0xFF: not animated), the kStandard* options and the mask's source (kStandardMask*, bits
    // 26-27); w: alpha mode (kAlpha*)
    RVK_PUBLIC uint4 params;
};

// Options of the standard surface, in StandardSurface.params.z.
// The alpha is the base colour's brightness (red + green + blue of its sRGB encoding, at most 1),
// for content whose base colour alpha holds something else.
RVK_PUBLIC static const uint kStandardAlphaFromBrightness = 0x2000000;
// The alpha is also times the detail colour texture's alpha (1 without it), as retail's alpha-tested
// static meshes combine them: a fence's wire cut-out is in its detail map.
RVK_PUBLIC static const uint kStandardAlphaTimesDetail = 0x1000000;
// The mask: a texture channel, 0..1, that drives the roughness (surface.x to .y, in place of the
// ORM texture's green) and the specular occlusion (detailColour.w to scales.w) together, for
// content that packs a smoothness mask into a texture's alpha. Its source, in params.z bits 26-27:
// none, the base colour texture's alpha (the alpha is then the base colour factor's alone), the
// detail colour texture's alpha or the normal map's alpha (each 1 without the texture).
RVK_PUBLIC static const uint kStandardMaskShift = 26;
RVK_PUBLIC static const uint kStandardMaskBits = 0xC000000;
RVK_PUBLIC static const uint kStandardMaskNone = 0;
RVK_PUBLIC static const uint kStandardMaskBaseAlpha = 1;
RVK_PUBLIC static const uint kStandardMaskDetailAlpha = 2;
RVK_PUBLIC static const uint kStandardMaskNormalAlpha = 3;

// The foliage surface (Material/Foliage.h, M5.4): a thin, two-sided surface for leaves and other
// plants: base colour, a normal map, roughness and occlusion from an ORM texture, an alpha mode,
// and diffuse transmission (SurfaceInputs.transmission). Texture indices and their neutral values
// as for the standard surface; the transmission mask (red) is 1 when absent. The ORM texture's
// blue (metalness) is not read: foliage is a dielectric.
RVK_PUBLIC struct FoliageSurface
{
    RVK_PUBLIC float4 baseColour;    // linear RGB and alpha, times the base colour texture
    // rgb: the transmission colour (linear, at most 1), times the base colour; w: the strength, the
    // share of the diffuse light transmitted rather than reflected (0..1), times the mask
    RVK_PUBLIC float4 transmission;
    // x, y: the roughness at ORM green 0 and 1; z: occlusion strength (ORM red); w: the strength of
    // the vertex's occlusion (MeshVertex.occlusion)
    RVK_PUBLIC float4 surface;
    // x: normal scale; y: alpha cutoff (kAlphaCutout); z, w: a forward-scattering lobe's strength
    // and exponent, kept for M6 and not read yet
    RVK_PUBLIC float4 shape;
    RVK_PUBLIC float4 uvTransform;   // uv * xy + zw
    // x: base colour, y: normal map, z: ORM, w: transmission mask
    RVK_PUBLIC uint4 textures;
    // x: sampler (bindless table index); y: the texture coordinate set; z: the kFoliage* options;
    // w: alpha mode (kAlpha*)
    RVK_PUBLIC uint4 params;
    // x: the specular occlusion (SurfaceInputs.specularOcclusion); yzw unused
    RVK_PUBLIC float4 reflection;
};
// FoliageSurface.params.z: the normals are the plant's volume normals (Foliage.h, volumeNormals).
RVK_PUBLIC static const uint kFoliageVolumeNormals = 1;

// The terrain surface (Material/TerrainSurface.h): up to kTerrainLayers layers blended by weights
// over a macro colour, each faded with distance to far values of its own, times up to
// kTerrainVariations variation terms, with baked shadow, occlusion and light. Its maps are world-space
// textures sampled by world position (TerrainMap). An instance's block is a TerrainSurface followed
// by kTerrainLayers TerrainLayer blocks (kTerrainBlockRows rows in all). Texture indices as for the
// standard surface: 0 is absent. Scales are per world unit: a projection's top plane reads
// (x, z) * scale.x, its side planes (z or x) * scale.y along u and y * scale.z + scale.w along v.
RVK_PUBLIC static const uint kTerrainLayers = 8;
RVK_PUBLIC static const uint kTerrainVariations = 2;
RVK_PUBLIC static const uint kTerrainWeightSlices = 3;  // ceil(kTerrainLayers / 3)
RVK_PUBLIC static const uint kTerrainSurfaceRows = 18;
RVK_PUBLIC static const uint kTerrainLayerRows = 6;
RVK_PUBLIC static const uint kTerrainBlockRows = 66;  // kTerrainSurfaceRows + kTerrainLayers * kTerrainLayerRows

// Projections of a terrain texture.
RVK_PUBLIC static const uint kProjectionTop = 0;        // the top plane only
RVK_PUBLIC static const uint kProjectionTriplanar = 1;  // three planes, weighted by the normal

// A channel that is not read (TerrainMap.texture.y).
RVK_PUBLIC static const uint kTerrainNoChannel = 0xFF;

// A texture over the world's x and z: texel (i, j) is centred at origin + (i, j) * spacing, rows
// along z.
RVK_PUBLIC struct TerrainMap
{
    // x: the texture (the sRGB view for the macro colour; a 2D array for the weights); y: the baked
    // map's channels, shadow in bits 0-7, occlusion in bits 8-15 (kTerrainNoChannel: 1) and, since
    // M6.7, light in bits 16-23 (kTerrainNoChannel: none); for the weights the slices; zw unused
    RVK_PUBLIC uint4 texture;
    // xy: world x and z of texel (0, 0)'s centre; zw: texels per world unit along x and z
    RVK_PUBLIC float4 placement;
};

RVK_PUBLIC struct TerrainSurface
{
    // x: layers in use (at most kTerrainLayers); y: the layers' and variations' sampler, z: the
    // maps' sampler (bindless table indices); w unused
    RVK_PUBLIC uint4 header;
    // x, y: the view distances where the layers start and finish fading out; z, w: the roughness
    // and the specular occlusion where no layer is drawn
    RVK_PUBLIC float4 fade;
    // xyz: the triplanar thresholds, subtracted from the normal's absolute components before they
    // become plane weights; w unused
    RVK_PUBLIC float4 triplanar;
    // Per variation term. x: texture; y: channels, the top plane's in bits 0-7, the side planes'
    // in bits 8-15, the strength map's in bits 16-23; z: projection (kProjection*); w unused
    RVK_PUBLIC uint4 variation[kTerrainVariations];
    RVK_PUBLIC float4 variationScale[kTerrainVariations];  // top, side u, side v, side v offset
    // x: the strength's factor at the view (1 where the layers have faded out); y: contrast, the
    // exponent of the term; zw unused
    RVK_PUBLIC float4 variationShape[kTerrainVariations];
    RVK_PUBLIC TerrainMap macro;     // the macro colour
    RVK_PUBLIC TerrainMap weights;   // the layers' weights, a 2D array
    RVK_PUBLIC TerrainMap strength;  // the variation terms' strengths, a term per channel
    RVK_PUBLIC TerrainMap baked;     // baked shadow, occlusion and light
    // rgb: the baked light's illuminance per unit of its channel, lux (M6.7); w unused
    RVK_PUBLIC float4 bakedLight;
};

// Layer options (TerrainLayer.params.w).
// The far colour is the colour texture's mean (its last mip) times the colour factor.
RVK_PUBLIC static const uint kTerrainFarFromMean = 1;

RVK_PUBLIC struct TerrainLayer
{
    // x: colour, y: normal map, z: side colour, w: side normal map (absent side textures fall
    // back to the top ones)
    RVK_PUBLIC uint4 textures;
    RVK_PUBLIC float4 colour;  // linear RGB factor, w: roughness
    RVK_PUBLIC float4 scale;   // top, side u, side v, side v offset
    // x: projection (kProjection*); y: the weights' slice; z: its channel (0-3); w: options
    // (kTerrainFar*)
    RVK_PUBLIC uint4 params;
    // x: normal scale; y: specular occlusion (SurfaceInputs.specularOcclusion); z: the specular
    // occlusion it fades to; w: the puddles, the colour texture's alpha times this (0: none)
    RVK_PUBLIC float4 shape;
    RVK_PUBLIC float4 fadeTo;  // linear RGB the colour fades to, w: the roughness it fades to
};

#ifdef __cplusplus
static_assert(sizeof(StandardSurface) == 8 * kRowBytes, "StandardSurface is 8 rows");
static_assert(sizeof(FoliageSurface) == 8 * kRowBytes, "FoliageSurface is 8 rows");
static_assert(sizeof(TerrainSurface) == kTerrainSurfaceRows * kRowBytes, "TerrainSurface rows");
static_assert(sizeof(TerrainLayer) == kTerrainLayerRows * kRowBytes, "TerrainLayer rows");
static_assert(kTerrainBlockRows == kTerrainSurfaceRows + kTerrainLayers * kTerrainLayerRows, "terrain block rows");
static_assert(sizeof(TerrainMap) == 2 * kRowBytes, "TerrainMap is 2 rows");
} // namespace gpu
} // namespace material
} // namespace rendvk
#endif


#endif // RENDVK_MATERIAL_BLOCKS_H
