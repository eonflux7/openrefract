// rend-rewrite M6.9: the glare sprites' blocks, written once for C++ and Slang (Gfx/ShaderShared.h gives
// the rules).
//
// GlareRecord is a sprite as the CPU writes it when it changes (Glare.cpp); the visibility pass
// (Shaders/glarevis.slang) and the draw (Shaders/glare.slang) read it by its slot, and the visibility
// buffer holds one float per slot. Native (README, Rules). Design: docs/subsystems/renderer/ (M6.9).
#ifndef RENDVK_GLARE_BLOCKS_H
#define RENDVK_GLARE_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace glare {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// The samples each sprite's visibility is measured with, one thread each.
RVK_PUBLIC static const uint kGlareSamples = 32;

RVK_PUBLIC struct GlareRecord
{
    // xyz: the sprite's world point (w 1), or the unit direction towards it from the viewer for a
    // sprite at infinity (w 0).
    RVK_PUBLIC float4 place;
    // x: half the sprite's side (metres; at infinity the tangent of half its angle); y: the radius of
    // the disc its visibility is measured over, in the same units; z, w: the fade by the angle from
    // the view's axis, saturate((cos + w) * z), none when z is 0.
    RVK_PUBLIC float4 size;
    // rgb: the luminance (cd/m2) per unit of the texture's linear colour; w: the visibility's time
    // constant (seconds).
    RVK_PUBLIC float4 colour;
    // x: the texture (its sRGB view; 0 draws nothing); y: the sampler; zw unused.
    RVK_PUBLIC uint4 refs;
};
RVK_PUBLIC static const uint kGlareRecordBytes = 64;

#ifdef __cplusplus
static_assert(sizeof(GlareRecord) == kGlareRecordBytes, "GlareRecord rows");
} // namespace gpu
} // namespace glare
} // namespace rendvk
#endif

#endif // RENDVK_GLARE_BLOCKS_H
