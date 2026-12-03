// rend-rewrite M5.12: the impostor surface's block, written once for C++ and Slang
// (Gfx/ShaderShared.h gives the rules).
//
// ImpostorSurface is the impostor model's parameter block (Impostor/Impostor.h): where its atlas is,
// how its views are laid out, and the shading inputs the atlas does not hold. Native (README, Rules).
// Design: docs/subsystems/renderer/ (M5.12, M5 decision 4).
#ifndef RENDVK_IMPOSTOR_BLOCKS_H
#define RENDVK_IMPOSTOR_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace impostor {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

RVK_PUBLIC struct ImpostorSurface
{
    // xyz: the centre of the sphere the views were taken around, in the mesh's units; w: its radius
    RVK_PUBLIC float4 sphere;
    // x: the views along each side of the atlas (the grid is x by x); y: 1 when the views cover the
    // upper hemisphere only, 0 for the whole sphere; z: the alpha cutoff; w: 1 once the atlas is baked
    RVK_PUBLIC float4 grid;
    // x: a view's size in texels at the top level; y: the atlas's size in texels; z: its mips; w unused
    RVK_PUBLIC float4 atlas;
    // x: perceptual roughness; y: specular occlusion; zw unused
    RVK_PUBLIC float4 surface;
    // rgb: the transmission's colour, times the base colour and the atlas's transmission share
    // (linear, at most 1); w unused
    RVK_PUBLIC float4 transmission;
    // x: the base colour atlas (sRGB-encoded RGB, coverage in alpha); y: the normal and depth atlas
    // (octahedral normal in rg, depth in b, transmission share / 2 in a); z: their sampler (bindless
    // table indices); w unused
    RVK_PUBLIC uint4 maps;
};

#ifdef __cplusplus
} // namespace gpu
} // namespace impostor
} // namespace rendvk
#endif

#endif // RENDVK_IMPOSTOR_BLOCKS_H
