// rend-rewrite M6.4: anti-aliasing, one of three settings (M6 decision 1): off, SMAA and temporal.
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
// detection (luma), blend weights and neighbourhood blending (External/smaa, Shaders/smaa.slang,
// the high preset) write the anti-aliased image into the swapchain.
//
// The setting is the console row `renderer.antiAliasing` (off, smaa or temporal), off at first unless
// BF2_REND_VK_ANTI_ALIASING names another; the video options map onto it in M6.11. Native (README,
// Rules): nothing here knows retail.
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
    temporal,
};

// The setting's name ("off", "smaa", "temporal"), and back; parse returns false for another name.
const char* name(Mode mode);
bool parse(const char* text, Mode& mode);

// The setting. A change takes effect when the next frame begins (beginFrame).
Mode mode();
void setMode(Mode mode);

// Starts a frame: applies a changed setting (the detail bias, the targets it no longer needs) and
// advances the jitter. Called when the scene begins, before anything is recorded with the bias.
void beginFrame();

// The frame's jitter in pixels, each in [-0.5, 0.5): the offset of the scene's image from the
// unjittered one (the Halton (2, 3) sequence, 8 frames long). 0, 0 unless temporal is on.
void jitter(float& x, float& y);

// The temporal resolve's inputs: the scene's colour, motion and mask targets, their size and this
// frame's jitter (pixels), and whether the last frame's history is unusable (a camera cut, a frame
// the scene did not draw).
struct ResolveInputs
{
    gfx::Texture colour;
    gfx::Texture motion;
    gfx::Texture mask;
    uint32_t width = 0;
    uint32_t height = 0;
    float jitter[2] = {0.0f, 0.0f};
    bool reset = false;
};

// Resolves this frame into the history, outside a pass, and returns the texture the tonemap reads:
// the new history; `in.colour` when temporal is off or the history could not be made (logged once).
gfx::Texture resolve(gfx::CommandList& cmd, const ResolveInputs& in);

// The target the tonemap writes into while SMAA is on, made at `width` by `height` (in the
// swapchain's format, with an sRGB view); the null handle when SMAA is off or its targets could not be made (logged
// once), in which case the tonemap writes the swapchain.
gfx::Texture smaaInput(uint32_t width, uint32_t height);

// Runs SMAA from smaaInput() into the swapchain, outside a pass.
void smaa(gfx::CommandList& cmd);

// Makes the pipelines and SMAA's two precomputed textures, once the device exists; later calls do
// nothing. release() destroys the targets and textures before the device goes.
void prepare();
void release();

} // namespace aa
} // namespace rendvk

#endif // RENDVK_SCENE_ANTIALIASING_H
