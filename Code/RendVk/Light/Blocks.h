// rend-rewrite M3.4: the lighting's frame block, written once for C++ and Slang (Gfx/ShaderShared.h
// gives the rules).
//
// C++ includes it (Light/Light.h); Shaders/lighting.slang includes it into its module, so every
// shader that imports `lighting` sees the same declaration. The scene puts one block in its frame
// constants (Shaders/frame.slang); the lighting check fills its own.
//
// Units: illuminance in lux, luminance in cd/m2, linear Rec. 709 RGB. Every value a lit pass writes
// into the scene is pre-exposed: luminance times `exposure.x`, so the RGBA16F scene target holds
// values near 1 whatever the light level. Native (README, Rules). Design: docs/subsystems/renderer/ (M3.4).
#ifndef RENDVK_LIGHT_BLOCKS_H
#define RENDVK_LIGHT_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace light {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// LightFrame.params.y: what the environment holds.
RVK_PUBLIC static const uint kEnvironmentNone = 0;   // no ambient light
RVK_PUBLIC static const uint kEnvironmentReady = 1;  // the cube, its SH and the DFG table are valid

RVK_PUBLIC struct LightFrame
{
    // xyz: the direction the sunlight travels, world space, unit length; w: 1 with a sun, 0 without
    RVK_PUBLIC float4 sunDirection;
    // rgb: the sun's illuminance on a surface facing it, lux; w unused
    RVK_PUBLIC float4 sunIlluminance;
    // x: exposure, the factor from luminance to scene values; y: its inverse; z: the environment's
    // intensity, the luminance of one unit of its stored radiance; w: the display intensity, the
    // luminance of one unit of a colour shown as it is (the fog's, the flare's)
    RVK_PUBLIC float4 exposure;
    // x: the prefiltered specular cube (bindless cube index), y: its mip count (mip m holds
    // perceptual roughness m / (count - 1)), z: the diffuse environment's nine SH coefficients
    // (a 9x1 bindless 2D texture of RGB radiance), w: the DFG table (bindless 2D, Karis's split-sum
    // scale and bias in red and green, by NoV along u and perceptual roughness along v)
    RVK_PUBLIC uint4 environment;
    // x: the sampler for the cube and the table (linear, clamped, bindless index); y: kEnvironment*;
    // z, w unused
    RVK_PUBLIC uint4 params;
};

#ifdef __cplusplus
static_assert(sizeof(LightFrame) == 5 * 16, "LightFrame is 5 rows");
} // namespace gpu
} // namespace light
} // namespace rendvk
#endif

#endif // RENDVK_LIGHT_BLOCKS_H
