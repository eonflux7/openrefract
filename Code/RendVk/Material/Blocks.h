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
// Native blocks only (README, Rules). Design: docs/rend-rewrite/ (M3.3).
#ifndef RENDVK_MATERIAL_BLOCKS_H
#define RENDVK_MATERIAL_BLOCKS_H

#ifdef __cplusplus
#include <cstdint>
namespace rendvk {
namespace material {
namespace gpu {
typedef uint32_t uint;
struct alignas(16) float4
{
    float x, y, z, w;
};
struct alignas(16) uint4
{
    uint32_t x, y, z, w;
};
struct alignas(16) int4
{
    int32_t x, y, z, w;
};
#define RVK_PUBLIC
#else
#define RVK_PUBLIC public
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
    RVK_PUBLIC float4 detailColour; // linear RGB, times the detail colour texture; w unused
    // x, y: the roughness at ORM green 0 and 1; z: metalness, times ORM blue; w: occlusion strength
    // (0 ignores the ORM red channel, 1 applies it fully)
    RVK_PUBLIC float4 surface;
    // x: base normal scale, y: detail normal scale (each scales the map's x and y), z: alpha cutoff
    // (kAlphaCutout), w unused
    RVK_PUBLIC float4 scales;
    RVK_PUBLIC float4 uvTransform;       // the main texture coordinates: uv * xy + zw
    RVK_PUBLIC float4 detailUvTransform; // the detail texture coordinates: uv * xy + zw
    // x: base colour, y: normal map, z: ORM, w: detail colour
    RVK_PUBLIC uint4 textures;
    // x: detail normal map; y: sampler (bindless table index); z: texture coordinate sets, the main
    // one in bits 0-7 and the detail one in bits 8-15; w: alpha mode (kAlpha*)
    RVK_PUBLIC uint4 params;
};

#ifdef __cplusplus
static_assert(sizeof(StandardSurface) == 8 * kRowBytes, "StandardSurface is 8 rows");
} // namespace gpu
} // namespace material
} // namespace rendvk
#endif

#undef RVK_PUBLIC

#endif // RENDVK_MATERIAL_BLOCKS_H
