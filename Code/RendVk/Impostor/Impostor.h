// rend-rewrite M5.12: impostors, the last level of a mesh's chain (M5 decision 4).
//
// An impostor stands for a variant of a mesh when the variant is small on screen: one quad that
// faces the camera and shows the variant as it was seen from the nearest of a grid of directions. The
// directions are an octahedral grid over the upper hemisphere (or the whole sphere): the atlas holds
// one view per grid point, each an orthographic picture of the variant's bounding sphere with its
// base colour and coverage, its normal, its depth and its transmission. A pixel of the quad blends the
// three views around the direction to the camera, each read where the pixel's ray meets that view's
// plane, so the views turn into one another as the camera moves. It is lit like the surface it stands
// for, by the shared light model with the instance's visibility and tint, through the air, and writes
// the depth its views recorded, so the ground and particles meet it where the mesh would be.
//
// Impostors are baked on the GPU when content loads: the variant's own parts are drawn into the
// atlas by each part's model through the bake pass (kBakePass), which a model offers by giving an
// entry for it (meshscene.slang, meshBake); a part whose model has none is left out (logged once per
// model). A bake waits for the next frame and draws a hidden instance of the mesh, so it needs the
// mesh registered and its materials made; bake() queues it again whenever its textures change.
// The atlas then gets mips (colour weighted by coverage) and coverage-preserving alpha
// (Texture/Coverage.h).
//
// An impostor is the chain's last level of a variant: a part whose geometry is quad() and whose
// material is the impostor's, culled, binned and drawn by the GPU scene like any other level
// (GpuScene/GpuScene.h). Until its first bake it draws nothing. Which variants get one is the
// content's choice; nothing here knows retail content (README, Rules). Not thread-safe: the render
// thread only. Design: docs/subsystems/renderer/ (M5.12).
#ifndef RENDVK_IMPOSTOR_IMPOSTOR_H
#define RENDVK_IMPOSTOR_IMPOSTOR_H

#include "../GpuScene/GpuScene.h"
#include "../Material/Material.h"
#include "../Mesh/Mesh.h"

#include <cstdint>

namespace rendvk {
namespace impostor {

// The material pass a model gives an entry for to be baked into impostors: two RGBA8 targets (base
// colour and coverage; normal, depth and transmission) and a reverse-Z D32F depth
// (meshscene.slang, MeshBakeOut).
constexpr const char* kBakePass = "impostor bake";

// The views along each side of the grid, and a view's size in texels: atlases of 384 by 384.
constexpr uint32_t kGrid = 8;
constexpr uint32_t kFrameTexels = 48;

// The projected radius in pixels below which a variant's impostor is drawn: its level's error is
// the sphere's radius over this (the scene draws a level whose error projects below a pixel), so a
// view is drawn at about its baked resolution or smaller.
constexpr float kPixels = 24.0f;

struct Desc
{
    // A sphere around everything the variant draws, in the mesh's units.
    float centre[3] = {0.0f, 0.0f, 0.0f};
    float radius = 0.0f;
    // Views from above the horizon only (plants, trees); else from every direction.
    bool hemisphere = true;
    float alphaCutoff = 0.5f;
    // Shading inputs the atlas does not hold.
    float roughness = 0.8f;
    float specularOcclusion = 1.0f;
    float transmissionColour[3] = {1.0f, 1.0f, 1.0f};  // linear, at most 1
    const char* name = nullptr;  // for logs; copied
};

struct Id
{
    uint32_t index = 0;
    uint32_t generation = 0;  // 0 only for the null handle
    explicit operator bool() const { return generation != 0; }
};

// Makes an impostor and its material instance (drawing nothing until baked). Returns the null
// handle, after logging why, for a sphere without a radius.
Id create(const Desc& desc);

// The impostor's material instance, for its level's part; the null handle for a stale one.
material::Instance materialOf(Id impostor);

// The level's error for a sphere of `radius`: radius / kPixels.
float levelError(float radius);

// The quad every impostor's level draws: four vertices with texture coordinates at the corners and
// six indices. Made on first use; lives until the device goes.
const mesh::Geometry* quad();

// Queues a bake of `variant` of `mesh` into the impostor at the next frame (again, if one was
// queued or done). The variant's own parts are drawn, not its levels.
void bake(Id impostor, gpuscene::MeshId mesh, uint32_t variant);

// Destroys the impostor, its atlas and its material instance.
void destroy(Id impostor);

// Records the queued bakes on `cmd`, outside a pass, after the GPU scene's records are uploaded
// (gpuscene::cull) and before the scene pass. At most kPerFrame a frame; the rest wait.
constexpr uint32_t kPerFrame = 8;
void update(gfx::CommandList& cmd);

// Registers the bake pass and the impostor model's entries, and gives the native models their bake
// entries (the standard and foliage surfaces). Called with the scene's prepare, before the material
// system makes its pipelines.
void prepare();

// Drops the atlases, the quad and the pipelines (the device is going); every impostor is baked again
// once the device is back.
void release();

struct Stats
{
    uint32_t impostors = 0;
    uint32_t baked = 0;      // bakes since start-up
    uint64_t atlasBytes = 0; // held now, mips included
    double milliseconds = 0.0;  // CPU time recording bakes, since start-up
};
Stats stats();

} // namespace impostor
} // namespace rendvk

#endif // RENDVK_IMPOSTOR_IMPOSTOR_H
