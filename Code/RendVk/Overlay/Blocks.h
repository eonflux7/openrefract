// rend-rewrite M5.7: the ground overlay's blocks, written once for C++ and Slang (Gfx/ShaderShared.h
// gives the rules).
//
// OverlayView is what the ground reads to sample a view's overlay (Shaders/overlay.slang);
// OverlayMesh is a writer mesh's vertex description, read by the write pass
// (Shaders/overlaywrite.slang) from a table the overlay writes each frame it draws.
// Native (README, Rules). Design: docs/subsystems/renderer/ (M5.7).
#ifndef RENDVK_OVERLAY_BLOCKS_H
#define RENDVK_OVERLAY_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace overlay {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::int4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// The most levels an overlay has.
RVK_PUBLIC static const uint kOverlayMaxLevels = 12;

// A view's overlay. Level L's texel (i, j) holds world texel (i + n * size, j + m * size) of its
// window, for the n and m that put it inside: the levels scroll toroidally and are sampled with
// wrapping, at world x / (texel * size), z / (texel * size).
RVK_PUBLIC struct OverlayView
{
    // x: the level count (0: no overlay); y: the levels' size in texels; z: the colour array (its
    // texels premultiplied linear colour and the coverage); w: the material array (the normal's x and
    // z as n * 0.5 + 0.5 and the roughness, each premultiplied)
    RVK_PUBLIC uint4 counts;
    // x: the sampler (linear, wrapping, anisotropic, one mip); yzw unused
    RVK_PUBLIC uint4 params;
    // x: the finest level's texel, metres; y: the texels at a window's edge not sampled; z: the texels
    // over which a level hands over to the next before that; w: the sampler's largest anisotropy
    RVK_PUBLIC float4 shape;
    // per level: x, y the world x and z of its window's first texel's corner; z its texel, metres; w 1
    // when the window holds its writers, 0 while it has not been drawn
    RVK_PUBLIC float4 levels[kOverlayMaxLevels];
};

// One attribute of a writer mesh's vertices (Overlay.h, Attribute): x its offset from the vertex
// range's start, y the stride, z its type (gfx::VertexElement, read by loadElement), w unused.
// A mesh's table entry, kOverlayMeshRows rows.
RVK_PUBLIC struct OverlayMesh
{
    RVK_PUBLIC uint4 vertices;  // x: the pool block (bindless buffer), y: the range's offset; zw unused
    RVK_PUBLIC uint4 position;
    RVK_PUBLIC uint4 texcoord0;
    RVK_PUBLIC uint4 texcoord1;
    RVK_PUBLIC uint4 coverage;  // absent (type unused): 1
    RVK_PUBLIC float4 scale;    // xyz: what positions are multiplied by; w: texture coordinates
};
RVK_PUBLIC static const uint kOverlayMeshRows = 6;

#ifdef __cplusplus
static_assert(sizeof(OverlayView) == (3 + kOverlayMaxLevels) * 16, "OverlayView rows");
static_assert(sizeof(OverlayMesh) == kOverlayMeshRows * 16, "OverlayMesh rows");
} // namespace gpu
} // namespace overlay
} // namespace rendvk
#endif

#endif // RENDVK_OVERLAY_BLOCKS_H
