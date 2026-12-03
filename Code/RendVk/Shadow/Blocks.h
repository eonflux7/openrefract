// rend-rewrite M6.6: the shadows' frame block, written once for C++ and Slang (Gfx/ShaderShared.h
// gives the rules).
//
// C++ includes it (Shadow/Shadow.h); Shaders/shadow.slang includes it into its module. The scene puts
// one in its frame constants (Shaders/frame.slang), which the shadow function reads
// (frame.slang, sunVisibility). Native (README, Rules). Design: docs/subsystems/renderer/ (M6.6).
#ifndef RENDVK_SHADOW_BLOCKS_H
#define RENDVK_SHADOW_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace shadow {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// The most cascades the sun has.
RVK_PUBLIC static const uint kShadowMaxCascades = 4;

// ShadowFrame::refs.w's debug bit: the surfaces are tinted by the cascade they read.
RVK_PUBLIC static const uint kShadowDebugCascades = 1;

// One cascade: an orthographic view along the sun, one layer of the cascade array.
RVK_PUBLIC struct ShadowCascade
{
    // A world point p's place in the cascade: u = dot(float4(p, 1), toShadow[0]) and v likewise
    // across the layer (0 to 1, v down its rows), and its depth (toShadow[2]) as the layer stores it,
    // reverse-Z (1 nearest the sun).
    RVK_PUBLIC float4 toShadow[3];
    // x: a texel's side, metres; y: metres along the sun per unit of depth; z: texels across the
    // layer; w: the cascade's half side, metres
    RVK_PUBLIC float4 params;
};

RVK_PUBLIC struct ShadowFrame
{
    // x: the cascade array (bindless 2D array index, D32F, reverse-Z); y: its comparison sampler
    // (greater-equal, linear, clamped); z: a point sampler, clamped, for the blocker search; w:
    // kShadowDebug* bits
    RVK_PUBLIC uint4 refs;
    // x: the cascades in use (0: none, the baked visibility everywhere); y: 1 when the handover between
    // two cascades may be dithered per pixel (temporal anti-aliasing resolves it), 0 to blend them;
    // z, w unused
    RVK_PUBLIC uint4 counts;
    // x: the reach, the view depth in metres beyond which the baked visibility has taken over; y: the
    // band before it over which it takes over, metres; z: the tangent of the sun's angular radius; w:
    // the band at a cascade's edge over which the next one takes over, as a share of the layer (uv)
    RVK_PUBLIC float4 shape;
    // x: the normal offset, in texels of the cascade read; y: the farthest an occluder is searched
    // for from its receiver, metres along the sun; z: the smallest filter radius, texels; w: the
    // largest, texels
    RVK_PUBLIC float4 filter;
    RVK_PUBLIC ShadowCascade cascades[kShadowMaxCascades];
};

#ifdef __cplusplus
static_assert(sizeof(ShadowCascade) == 4 * 16, "ShadowCascade is 4 rows");
static_assert(sizeof(ShadowFrame) == 4 * 16 + kShadowMaxCascades * sizeof(ShadowCascade), "ShadowFrame rows");
} // namespace gpu
} // namespace shadow
} // namespace rendvk
#endif

#endif // RENDVK_SHADOW_BLOCKS_H
