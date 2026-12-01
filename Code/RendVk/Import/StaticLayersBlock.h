// rend-rewrite M3.5: the parameter block of the retail static layers, a shading model the retail
// import layer owns (Import/StaticMesh.h), written once for C++ and Slang (Gfx/ShaderShared.h gives
// the rules).
//
// It takes the static-mesh materials with dirt or crack layers, which read texture coordinate sets of
// their own and cannot be baked into one texture at load (M3.2). Shaders/staticlayers.slang
// composites the layers as retail's static-mesh shader does and hands the lighting the standard
// surface's kind of inputs (SurfaceInputs): base colour times detail times dirt, crack blended over
// by its alpha; the normal map on the base or the detail coordinates, blended towards the crack
// normal map by the crack's alpha. Roughness and specular occlusion move together with the mask, the
// detail layer's alpha (options.y), between the surface-class table's values; metalness is a constant (the surface-class table,
// Import/StaticMesh.cpp). Retail layer (README, Rules): no native code names it.
#ifndef RENDVK_IMPORT_STATIC_LAYERS_BLOCK_H
#define RENDVK_IMPORT_STATIC_LAYERS_BLOCK_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace retail {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// StaticLayers.options.x: which layer's texture coordinates the normal map reads.
RVK_PUBLIC static const uint kStaticLayersNormalNone = 0;    // no normal map
RVK_PUBLIC static const uint kStaticLayersNormalBase = 1;    // the base set
RVK_PUBLIC static const uint kStaticLayersNormalDetail = 2;  // the detail set

// StaticLayers.options.y: where the mask comes from.
RVK_PUBLIC static const uint kStaticLayersMaskNone = 0;
RVK_PUBLIC static const uint kStaticLayersMaskDetailAlpha = 1;  // the detail layer's alpha

// A texture index is a bindless 2D texture; 0 means the layer is absent (base and detail read as
// white, dirt as white, crack as transparent, normal maps as flat). Colour layers are read through
// their sRGB views. Normal maps are tangent-space as the standard surface reads them (Blocks.h).
RVK_PUBLIC struct StaticLayers
{
    // x: unused (the roughness is in `reflection`), y: metalness, z: alpha cutoff (cutout), w: normal
    // scale
    RVK_PUBLIC float4 surface;
    // base, detail, dirt and crack colour textures
    RVK_PUBLIC uint4 colours;
    // x: normal map, y: crack normal map, z: sampler (bindless table index), w: alpha mode
    // (Material/Blocks.h, kAlpha*)
    RVK_PUBLIC uint4 maps;
    // the texture coordinate sets of the base, detail, dirt and crack layers
    RVK_PUBLIC uint4 sets;
    // x: kStaticLayersNormal*; y: kStaticLayersMask*; z, w unused
    RVK_PUBLIC uint4 options;
    // x, y: the roughness at mask 0 and 1; z, w: the specular occlusion at mask 0 and 1
    // (SurfaceInputs.specularOcclusion); without a mask, y and w
    RVK_PUBLIC float4 reflection;
};

#ifdef __cplusplus
static_assert(sizeof(StaticLayers) == 6 * 16, "StaticLayers is 6 rows");
} // namespace gpu
} // namespace retail
} // namespace rendvk
#endif

#endif // RENDVK_IMPORT_STATIC_LAYERS_BLOCK_H
