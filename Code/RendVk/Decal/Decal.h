// rend-rewrite M5.8: projected decals on any surface (decision 6, 16).
//
// A decal is an oriented box with a material, projected onto the surfaces inside it along its y
// axis. A world decal sits in the world and applies to every surface that takes world decals (the
// ground, and instances added with gpuscene::InstanceDesc::worldDecals); an attached decal sits in
// an instance's space, or one of its joints', follows it as it moves and applies to that instance's
// pixels only, so it never spills onto what lies behind or beside it. A surface takes decals where
// its material allows it (material::State::decals, every opaque and cut-out material by default):
// it applies the decals at a pixel to its inputs before lighting (Shaders/decal.slang), so they are
// lit as the surface is.
//
// The CPU hands over decals when they are added and removed, nothing per frame. Each frame a compute
// pass places the live decals with the GPU scene's transforms, fades them by age and distance, culls
// them against the view and writes them in age order into the frame's list, which the froxel grid
// bins (Froxel/Froxel.h); a pixel walks its cell's decals oldest first, so newer ones lie over older
// ones. Up to kCapacity decals live at once; adding one more removes the oldest.
//
// No D3D or engine type appears here, and nothing here knows retail content (README, Rules).
// Design: docs/subsystems/renderer/ (M5.8).
#ifndef RENDVK_DECAL_DECAL_H
#define RENDVK_DECAL_DECAL_H

#include "Blocks.h"

#include "../Gfx/Device.h"
#include "../GpuScene/GpuScene.h"
#include "../Scene/Scene.h"

#include <cstdint>

namespace rendvk {
namespace decal {

constexpr uint32_t kCapacity = 2048;
constexpr uint32_t kNoJoint = 0xFFFFFFFFu;

struct DecalId
{
    uint32_t index = 0;
    uint32_t generation = 0;  // 0 only for the null handle
    explicit operator bool() const { return generation != 0; }
};

struct Desc
{
    // The owner: the null handle for a world decal. An attached decal is placed in the owner's
    // space, or `joint`'s (gpuscene::setJoints) when it names one the instance has, and is removed
    // with its owner.
    gpuscene::InstanceId owner;
    uint32_t joint = kNoJoint;
    // The box [-1, 1]^3 into the owner's space (or the world): 16 floats, row vectors, affine. Its
    // rows are the box's half axes x, y (the axis it projects along) and z, then its centre.
    const float* place = nullptr;
    // The colour texture (linear RGB through its sRGB view, alpha the coverage) and an optional
    // tangent-space normal map, read at uv[0..1] + (box x, box z) * 0.5 + 0.5 times uv[2..3].
    gfx::Texture colour;
    gfx::Texture normal;
    float uv[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    float tint[3] = {1.0f, 1.0f, 1.0f};  // linear multiplier on the colour texture
    float opacity = 1.0f;
    float roughness = -1.0f;  // taken where the decal covers; below 0: the surface's own
    float metalness = -1.0f;
    float normalStrength = 1.0f;
    // The angles between the surface's normal and the box's y axis at which the decal starts to fade
    // and is gone, in degrees.
    float fadeAngleStart = 60.0f;
    float fadeAngleEnd = 80.0f;
    // The distances from the camera at which it starts to fade and is gone; an end of 0 does not
    // fade it by distance.
    float fadeDistanceStart = 0.0f;
    float fadeDistanceEnd = 0.0f;
    // Its lifetime in seconds of the decals' clock (advance), 0 until removed, and the age at which it
    // starts to fade out; it is removed at the end of its lifetime.
    float lifetime = 0.0f;
    float fadeOutAge = 0.0f;
};

// Adds a decal; it draws from the next frame on. Returns the null handle, after logging why, for no
// placement, no colour texture or a stale owner.
DecalId add(const Desc& desc);
void remove(DecalId decal);
bool alive(DecalId decal);
// Removes every decal.
void clear();

// Whether decals draw at all (on by default); off, frame() hands the surfaces none and they are kept.
void setEnabled(bool enabled);

// Advances the decals' clock by `seconds`; decals past their lifetime are removed.
void advance(float seconds);

// The frame's pass, outside a pass on `cmd`, after the GPU scene's culling pass (gpuscene::cull) and
// with the frame constants written: removes the decals whose owner is gone, uploads the changes,
// places, fades and culls the live decals and bins them into the view's grid.
void update(gfx::CommandList& cmd, const scene::View& view, const scene::FrameRef& frame,
            const froxel::gpu::FroxelGrid& grid);

// What the frame constants carry for the surfaces (Decal/Blocks.h); none when no decal lives.
gpu::DecalFrame frame();

// Makes the pass's pipeline and buffers. Called with the scene's (scene::prepare).
void prepare();
// Drops the GPU buffers; the decals stay and are uploaded again. Called with the scene's.
void release();

struct Stats
{
    uint32_t live = 0;
    uint32_t added = 0;     // since the last stats() call
    uint32_t recycled = 0;  // removed to make room, likewise
};
Stats stats();

} // namespace decal
} // namespace rendvk

#endif // RENDVK_DECAL_DECAL_H
