// rend-rewrite M6.4: anti-aliasing, one of four settings (M6 decision 1, amended 2026-12-01): off,
// SMAA, SMAA T2x and temporal.
//
// Temporal: the scene's projection is jittered by a sub-pixel offset that changes every frame
// (jitter), every opaque pass writes its motion since the last frame into the scene's motion target
// and the blended draws and the water their share into its mask (Scene.h); after the scene, a
// resolve pass reprojects a history of the linear HDR scene by the motion, clips it to the current
// neighbourhood's colours and blends the current frame into it (Shaders/temporal.slang). The
// tonemap then reads the history. While it is on, surface textures sample finer mips (the device's
// detail bias, Gfx/Device.h). The history is dropped on a camera cut and when the targets change
// size.
//
// SMAA: the tonemap writes into a target of its own, and the reference implementation's edge
// detection (luma, its threshold lowered where the scene's depth has an edge), blend weights and
// neighbourhood blending (External/smaa, Shaders/smaa.slang, the ultra preset) write the
// anti-aliased image into the swapchain.
//
// SMAA T2x: SMAA on a scene jittered between two sub-pixel offsets in turn, each frame's result
// blended with the last one's reprojected by the motion, less where their motions differ (the
// reference's temporal resolve) or the mask is set.
//
// The two temporal settings end with a contrast-adaptive sharpening of the tonemapped image
// (Shaders/sharpen.slang), as strong as the sharpen setting says; 0 leaves it out.
//
// The settings are the console rows `renderer.antiAliasing` (off, smaa, smaa-t2x or temporal), off at
// first unless BF2_REND_VK_ANTI_ALIASING names another, and `renderer.sharpen`. The anti-aliasing
// video option sets the mode when it changes (Adapter/VideoOptions.cpp) unless that variable is set. Native (README, Rules): nothing here knows retail.
#ifndef RENDVK_SCENE_ANTIALIASING_H
#define RENDVK_SCENE_ANTIALIASING_H

#include "../Gfx/Device.h"

#include <cstdint>

namespace rendvk {
namespace aa {

enum class Mode : uint8_t
{
    off,
    smaa,
    smaaT2x,
    temporal,
};

// The setting's name ("off", "smaa", "smaa-t2x", "temporal"), and back; parse returns false for
// another name.
const char* name(Mode mode);
bool parse(const char* text, Mode& mode);

// The setting. A change takes effect when the next frame begins (beginFrame).
Mode mode();
void setMode(Mode mode);

// The sharpening after the temporal settings, 0 (none) to 1 (the most), and its default. A value
// outside is clamped. It takes effect on the next frame.
constexpr float kDefaultSharpen = 0.5f;
float sharpen();
void setSharpen(float amount);

// Starts a frame: applies a changed setting (the detail bias, the targets it no longer needs) and
// advances the jitter. Called when the scene begins, before anything is recorded with the bias.
void beginFrame();

// The frame's jitter in pixels, each in [-0.5, 0.5): the offset of the scene's image from the
// unjittered one. Temporal: the Halton (2, 3) sequence, 8 frames long; SMAA T2x: a quarter pixel
// diagonally each way in turn; otherwise 0, 0.
void jitter(float& x, float& y);

// How many frames the dithered fades' pattern moves through before it repeats: 16 for temporal, 2
// for SMAA T2x (whose resolve averages two frames), 1 (it does not move) otherwise.
uint32_t ditherPhases();

// What the passes after the scene read: the scene's colour, motion and mask targets and its depth,
// their size, this frame's jitter (pixels), the view's near and far distances (the depth is
// reverse-Z), and whether the last frame is unusable (a camera cut, a frame the scene did not draw).
struct FrameInputs
{
    gfx::Texture colour;
    gfx::Texture motion;
    gfx::Texture mask;
    gfx::Texture depth;
    uint32_t width = 0;
    uint32_t height = 0;
    float jitter[2] = {0.0f, 0.0f};
    float nearPlane = 0.0f;
    float farPlane = 0.0f;
    bool reset = false;
    // What the last pass writes instead of the swapchain (M6.10: the camera feed's input, in the
    // swapchain's format); the null handle for the swapchain.
    gfx::Texture output;
};

// Resolves this frame into the history, outside a pass, and returns the texture the tonemap reads:
// the new history; `in.colour` when temporal is off or the history could not be made (logged once).
gfx::Texture resolve(gfx::CommandList& cmd, const FrameInputs& in);

// The target the tonemap writes into, made at `width` by `height` (in the swapchain's format, with
// an sRGB view): SMAA's input, or the sharpening's; the null handle when neither runs or their
// targets could not be made (logged once), in which case the tonemap writes the swapchain.
gfx::Texture tonemapTarget(uint32_t width, uint32_t height);

// Runs what follows the tonemap into the swapchain (or `in.output`), outside a pass: SMAA (and SMAA T2x's resolve)
// and the sharpening. Does nothing when tonemapTarget() returned the null handle this frame.
void finish(gfx::CommandList& cmd, const FrameInputs& in);

// Makes the pipelines and SMAA's two precomputed textures, once the device exists; later calls do
// nothing. release() destroys the targets and textures before the device goes.
void prepare();
void release();

} // namespace aa
} // namespace rendvk

#endif // RENDVK_SCENE_ANTIALIASING_H
