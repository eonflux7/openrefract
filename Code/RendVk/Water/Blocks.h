// rend-rewrite M5.11: the water's blocks, written once for C++ and Slang (Gfx/ShaderShared.h gives
// the rules).
//
// WaterSurface is the water surface model's parameter block (Water/Water.h, the material system's
// "water surface"); WaterFrame is what the frame constants carry for drawing water: the wave
// cascades the simulation wrote this frame, the scene's depth and the sun's visibility over the
// ground. Native (README, Rules). Design: docs/subsystems/renderer/ (M5.11, M5 decision 8).
#ifndef RENDVK_WATER_BLOCKS_H
#define RENDVK_WATER_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace water {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// The number of wave cascades: the level's spectrum split into bands simulated at three scales.
RVK_PUBLIC static const uint kWaterCascades = 3;

// A body of water: how light travels in it, which of the level's waves it shows, its shore and its
// foam. Coefficients are per metre, linear Rec. 709; colours are linear.
RVK_PUBLIC struct WaterSurface
{
    // rgb: the absorption coefficient; w: the perceptual roughness of the surface without waves
    RVK_PUBLIC float4 absorption;
    // rgb: the scattering coefficient (isotropic); w: unused
    RVK_PUBLIC float4 scattering;
    // xyz: the weight of each cascade's waves (0 flat to 1 as simulated), largest first; w: the
    // strength of the foam where the waves fold
    RVK_PUBLIC float4 waves;
    // x: the depth below the surface over which it fades in at the shore (m); y: the depth over
    // which shore foam fades out (m); z: the shore foam's strength; w: unused
    RVK_PUBLIC float4 shore;
    // rgb: the foam's albedo; w: its perceptual roughness
    RVK_PUBLIC float4 foam;
};

// What the frame constants carry for drawing water (Shaders/frame.slang).
RVK_PUBLIC struct WaterFrame
{
    // xyz: each cascade's texture (bindless 2D: the mean slope along x and z, the mean square slope
    // and the foam, with mips), 0 while the simulation has not run (flat water); w: their sampler
    // (trilinear, wrapping, anisotropic)
    RVK_PUBLIC uint4 cascades;
    // xyz: each cascade's texture coordinates per metre (1 / its size); w: the mean square slope of
    // the waves shorter than the finest cascade resolves, which its weight scales
    RVK_PUBLIC float4 scales;
    // x: the scene's depth (bindless 2D; read in place while the water draws), y: the sun's
    // visibility over the ground (bindless 2D; 0 none), z: its channel, w: the sampler for both
    // (linear, clamped)
    RVK_PUBLIC uint4 refs;
    // The visibility map's texel (i, j) centred at world x = x + i / z, z = y + j / w
    RVK_PUBLIC float4 sunMap;
    // x: the heightfield's region table (bindless buffer; 0 none), whose ground under the surface
    // gives the shore its depth; yzw unused
    RVK_PUBLIC uint4 ground;
};

#ifdef __cplusplus
static_assert(sizeof(WaterFrame) == 5 * 16, "WaterFrame is 5 rows");
} // namespace gpu
} // namespace water
} // namespace rendvk
#endif

#endif // RENDVK_WATER_BLOCKS_H
