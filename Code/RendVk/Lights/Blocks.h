// rend-rewrite M6.7: the local lights' blocks, written once for C++ and Slang (Gfx/ShaderShared.h
// gives the rules).
//
// LocalLight is one light of the frame's list as the CPU writes it (Lights/Lights.cpp); LocalFace is
// one face of a light's shadow, a perspective view from the light into a slot of a shadow atlas,
// read both by the shading and by the vertex stage that draws casters into the slot
// (Shaders/meshscene.slang, meshLocalClip); LocalLightFrame is what the frame constants carry for the
// surfaces to find and shade the lights at a point (Shaders/locallight.slang). Native (README,
// Rules). Design: docs/subsystems/renderer/ (M6.7).
#ifndef RENDVK_LIGHTS_BLOCKS_H
#define RENDVK_LIGHTS_BLOCKS_H

#include "../Gfx/ShaderShared.h"
// Slang modules that include this one import froxel.slang, which holds Froxel/Blocks.h's types.
#ifdef __cplusplus
#include "../Froxel/Blocks.h"
#endif

#ifdef __cplusplus
namespace rendvk {
namespace lights {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
using ::rendvk::froxel::gpu::FroxelGrid;
using ::rendvk::froxel::gpu::FroxelList;
#endif

// The most lights a frame lists.
RVK_PUBLIC static const uint kLocalLightCapacity = 512;
// Where the faces start after the lights in the frame's buffer (LocalLightFrame::refs).
RVK_PUBLIC static const uint kLocalFacesBytes = kLocalLightCapacity * 64;

// LocalLight::shape.y bits.
// The light stands in for light baked into the surfaces (the lightmaps' baked point light): each
// point weights it by LocalLightFrame::fade and the baked light by the complement.
RVK_PUBLIC static const uint kLocalLightBakedFallback = 1;
// A spot: lit within the cone around `spot.xyz`.
RVK_PUBLIC static const uint kLocalLightSpot = 2;

// LocalLightFrame::samplers.w: the surfaces are tinted by the number of lights their cell holds.
RVK_PUBLIC static const uint kLocalDebugCells = 1;

// One light.
RVK_PUBLIC struct LocalLight
{
    // xyz: its position, world space; w: its range, metres (its light is windowed to 0 there)
    RVK_PUBLIC float4 position;
    // rgb: its luminous intensity, candela, linear Rec. 709; w: the radius of its source, metres
    RVK_PUBLIC float4 intensity;
    // xyz: a spot's axis (the direction its light travels), unit length; w: the cosine of the cone's
    // outer half angle, where its light is gone
    RVK_PUBLIC float4 spot;
    // x: the cosine of the cone's inner half angle, where its light is whole (asfloat); y:
    // kLocalLight* bits; z: its first face in the faces buffer; w: its faces (0 unshadowed, 1 a
    // single face along the spot's axis, 6 a cube: +x, -x, +y, -y, +z, -z)
    RVK_PUBLIC uint4 shape;
};

// One face of a light's shadow: a perspective view from the light, reverse-Z, drawn into a slot of
// one of the two atlases (the cached faces' and the live ones', LocalLightFrame::refs).
RVK_PUBLIC struct LocalFace
{
    // A world point p's clip position in the face: component j is dot(float4(p, 1), toClip[j]),
    // Vulkan's clip space (y down), its depth reverse-Z (1 at the near plane)
    RVK_PUBLIC float4 toClip[4];
    // The face's normalised x, y (-1 to 1, the guard band included) into the atlas's texture
    // coordinates: uv = xy * slot.xy + slot.zw
    RVK_PUBLIC float4 slot;
    // x: the near plane, metres; y: the far plane; z: the tangent of the face's half angle, the
    // guard band included; w: the slot's side, texels
    RVK_PUBLIC float4 params;
    // x: the atlas (0 the cached faces', 1 the live ones'); yzw unused
    RVK_PUBLIC uint4 refs;
};

// What the frame constants carry for the local lights.
RVK_PUBLIC struct LocalLightFrame
{
    // A world point's place in the scene camera's image, for its cell in the grid: clip component j
    // is dot(float4(p, 1), cellFromWorld[j]) (Vulkan's clip space, unjittered); every view's
    // surfaces find their lights through the scene camera's grid (the overlay's included)
    RVK_PUBLIC float4 cellFromWorld[4];
    // A world point's depth along the scene camera's view: dot(float4(p, 1), depthRow)
    RVK_PUBLIC float4 depthRow;
    // xyz: the scene camera's position; w: the target's width, pixels
    RVK_PUBLIC float4 camera;
    RVK_PUBLIC FroxelGrid grid;
    // The lights binned into the grid; list.buffers.x 0: none
    RVK_PUBLIC FroxelList list;
    // x: the buffer of the lights and the faces; y: the lights' byte offset in it (LocalLight), the
    // faces (LocalFace) kLocalFacesBytes after them; z: the cached faces' atlas, w: the live faces'
    // atlas (bindless 2D, D32F, reverse-Z)
    RVK_PUBLIC uint4 refs;
    // x: the comparison sampler (greater-equal, linear, clamped); y: a point sampler, clamped; z:
    // the target's height, pixels (asfloat); w: kLocalDebugCells to tint every surface by the lights
    // of its cell
    RVK_PUBLIC uint4 samplers;
    // x: the distance from the camera within which the baked-fallback lights light at runtime, metres;
    // y: the band before it over which they fade into the baked light; z: the largest filter radius,
    // texels; w: the normal offset, texels at the receiver
    RVK_PUBLIC float4 fade;
};

#ifdef __cplusplus
static_assert(sizeof(LocalLight) == 64, "LocalLight rows");
static_assert(sizeof(LocalFace) == 112, "LocalFace rows");
static_assert(sizeof(LocalLightFrame) == 4 * 16 + 2 * 16 + sizeof(FroxelGrid) + sizeof(FroxelList) + 3 * 16,
              "LocalLightFrame rows");
} // namespace gpu
} // namespace lights
} // namespace rendvk
#endif

#endif // RENDVK_LIGHTS_BLOCKS_H
