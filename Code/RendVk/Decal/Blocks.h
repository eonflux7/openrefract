// rend-rewrite M5.8: the decals' blocks, written once for C++ and Slang (Gfx/ShaderShared.h gives the
// rules).
//
// DecalRecord is a live decal as the CPU writes it when the decal is added (Decal.cpp), placed in its
// owner's space; DecalItem is a decal drawn this frame, placed in the world, as the decals' pass
// writes it (Shaders/decalcull.slang); DecalFrame is what a surface needs to find and apply the
// decals at a pixel (Shaders/decal.slang), carried by the frame constants. Native (README, Rules).
// Design: docs/subsystems/renderer/ (M5.8).
#ifndef RENDVK_DECAL_BLOCKS_H
#define RENDVK_DECAL_BLOCKS_H

#include "../Gfx/ShaderShared.h"
// Slang modules that include this one import froxel.slang, which holds Froxel/Blocks.h's types.
#ifdef __cplusplus
#include "../Froxel/Blocks.h"
#endif

#ifdef __cplusplus
namespace rendvk {
namespace decal {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
using ::rendvk::froxel::gpu::FroxelList;
#endif

// No owner: a world decal (DecalRecord::owner.x, DecalItem::refs.z); no joint (owner.y).
RVK_PUBLIC static const uint kDecalNoOwner = 0xFFFFFFFF;
RVK_PUBLIC static const uint kDecalNoJoint = 0xFFFFFFFF;

// A decal. Its box is [-1, 1] on each axis of box space; y is the axis it projects along, and a
// surface takes it where it faces along +y. Texture coordinates are uv.xy + (p.x, p.z) * 0.5 + 0.5
// times uv.zw at box point p.
RVK_PUBLIC struct DecalRecord
{
    // Box space into the owner's space (an instance's, a joint's, or the world): coordinate j is
    // dot(float4(p, 1), place[j]).
    RVK_PUBLIC float4 place[3];
    RVK_PUBLIC uint4 owner;      // x: the instance's row or kDecalNoOwner; y: its joint or kDecalNoJoint
    RVK_PUBLIC uint4 textures;   // x: the colour texture (sRGB view, alpha the coverage); y: the normal map; 0 none
    RVK_PUBLIC float4 uv;
    RVK_PUBLIC float4 colour;    // rgb: linear multiplier on the texture; a: opacity
    // x: roughness, y: metalness, each taken where the decal covers (below 0: the surface's own); z:
    // the normal map's strength; w unused
    RVK_PUBLIC float4 surface;
    // x, y: the cosine of the angle between the surface's normal and +y at which the decal starts to
    // fade and at which it is gone; z, w: the distance from the camera at which it starts to fade
    // and at which it is gone (w 0: no distance fade)
    RVK_PUBLIC float4 fade;
    // x: the time it was added (the decals' clock, seconds); y: its lifetime (0: until removed); z:
    // the age at which it starts to fade out; w unused
    RVK_PUBLIC float4 time;
};
RVK_PUBLIC static const uint kDecalRecordBytes = 160;

// A decal drawn this frame, in the world.
RVK_PUBLIC struct DecalItem
{
    // The world into box space: coordinate j is dot(float4(world, 1), toBox[j]).
    RVK_PUBLIC float4 toBox[3];
    RVK_PUBLIC float4 axis;      // xyz: +y of the box in the world, unit length; w: the opacity, fades applied
    RVK_PUBLIC float4 uv;
    RVK_PUBLIC float4 colour;    // rgb as the record's; a: the normal map's strength
    // x: roughness, y: metalness (as the record's); z, w: the record's angle fade
    RVK_PUBLIC float4 surface;
    RVK_PUBLIC uint4 refs;       // x: colour texture, y: normal map, z: the owner's row or kDecalNoOwner; w unused
};
RVK_PUBLIC static const uint kDecalItemBytes = 128;

// The decals a frame's surfaces apply: the items and their list in the frame's grid (FroxelGrid,
// the frame constants'). list.buffers.x 0: none (no decals, or a view without them).
RVK_PUBLIC struct DecalFrame
{
    RVK_PUBLIC FroxelList list;
    RVK_PUBLIC uint4 items;  // x: the items' buffer (DecalItem); y: the sampler (linear, clamped, anisotropic); zw unused
};

#ifdef __cplusplus
static_assert(sizeof(DecalRecord) == kDecalRecordBytes, "DecalRecord rows");
static_assert(sizeof(DecalItem) == kDecalItemBytes, "DecalItem rows");
static_assert(sizeof(DecalFrame) == 48, "DecalFrame rows");
} // namespace gpu
} // namespace decal
} // namespace rendvk
#endif

#endif // RENDVK_DECAL_BLOCKS_H
