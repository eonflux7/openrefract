// rend-rewrite M6.8: the fog's frame block, written once for C++ and Slang (Gfx/ShaderShared.h gives
// the rules).
//
// C++ includes it (Fog/Fog.h); Shaders/fog.slang includes it into its module, so every shader that
// imports `fog` sees the same declaration. The scene's frame constants carry one block
// (Shaders/frame.slang) and so does the sky's record (Shaders/sky.slang). A block of zeros is no fog.
//
// Colours are in the environment's units (Light/Blocks.h, LightFrame.exposure.z gives the luminance
// of one unit), so the sky, which draws in them, and the lit surfaces, which multiply them by the
// environment's intensity and the exposure, take the same colour. fog::frame makes them from the
// level's display colours; the scene converts them (Scene.cpp, the display over the environment's
// intensity). Native (README, Rules). Design:
// docs/subsystems/renderer/ (M6.8).
#ifndef RENDVK_FOG_BLOCKS_H
#define RENDVK_FOG_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace fog {
namespace gpu {
using ::rendvk::gpu::float4;
#endif

RVK_PUBLIC struct FogFrame
{
    // x: the extinction at the reference height, per metre (0: no fog); y: the distance from the
    // viewer at which the fog starts, metres; z: the reference height, world y; w: the height
    // falloff, per metre (the extinction is multiplied by exp(-w (y - z)); 0: none)
    RVK_PUBLIC float4 medium;
    // rgb: the fog's colour, linear; w: the range, metres: the transmittance is scaled to 0 over its
    // last part (window.x), so the view ends in full fog (0: no range)
    RVK_PUBLIC float4 colour;
    // rgb: the sun's added colour where the fog looks towards the sun, linear; w: the lobe's
    // sharpness, the power of the cosine to the sun
    RVK_PUBLIC float4 sun;
    // xyz: the direction towards the sun, world space, unit length; w: unused
    RVK_PUBLIC float4 sunDirection;
    // x: where the range's window starts, as a share of the range; y: the sine of the elevation
    // over which the sky eases from full fog at the horizon to its own colour; z, w: unused
    RVK_PUBLIC float4 window;
};

#ifdef __cplusplus
static_assert(sizeof(FogFrame) == 5 * 16, "FogFrame is 5 rows");
} // namespace gpu
} // namespace fog
} // namespace rendvk
#endif

#endif // RENDVK_FOG_BLOCKS_H
