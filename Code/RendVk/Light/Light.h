// rend-rewrite M3.4: the native lighting's CPU side: exposure, and the environment that gives every
// lit surface its ambient light.
//
// The environment is a cube of the sky as seen from the scene, captured from whatever draws the sky
// (a capture source, offered each frame) when what it draws changes, and filtered into what the
// lighting reads (Light/Blocks.h, LightFrame.environment): a cube prefiltered per mip level for the
// GGX lobe of one roughness, the nine SH coefficients of its radiance for diffuse light, and the
// DFG table, made once. Shaders/lighting.slang shades with them; Shaders/environment.slang filters.
//
// The cube stores the source's radiance in the source's own units; LightFrame.exposure.z, the
// environment's intensity, gives the luminance of one unit. Not thread-safe; the renderer's thread
// only. Native (README, Rules): no D3D, engine or retail type appears here. Design:
// docs/rend-rewrite/ (M3.4).
#ifndef RENDVK_LIGHT_LIGHT_H
#define RENDVK_LIGHT_LIGHT_H

#include "Blocks.h"

#include "../Gfx/Device.h"

#include <cstdint>

namespace rendvk {
namespace light {

// The format a capture source draws into, with no depth target.
constexpr gfx::Format kCaptureFormat = gfx::Format::rgba16Float;
// The captured cube's face size and mip levels; the source draws every level itself.
constexpr uint32_t kCaptureSize = 128;
constexpr uint32_t kCaptureMips = 5;

// Saturation-based exposure: the factor from luminance to scene values for a camera at `ev100`,
// 1 / (1.2 * 2^ev100), so a luminance of 1.2 * 2^ev100 cd/m2 is 1.
float exposureFromEv100(float ev100);

// Draws the sky into one mip level of one face of the capture cube, in a pass that is already open
// (kCaptureFormat, no depth). `worldToClip` is a row-vector matrix, 16 floats row by row, from a
// world-space position relative to the capture point (the camera) to Vulkan clip space, y down;
// depth is not used. The source draws its sky's radiance unexposed, in its own units.
using DrawCapture = void (*)(gfx::CommandList& cmd, const float* worldToClip, void* user);

struct CaptureSource
{
    uint64_t key = 0;  // identifies what the source draws; a different key captures again
    DrawCapture draw = nullptr;
    void* user = nullptr;
};

// Offers the sky drawn this frame. If its key differs from that of the last capture, update()
// captures it this frame. `user` must stay valid until update() has run.
void offer(const CaptureSource& source);

// Captures and filters the environment if a source offered this frame is due, then forgets the
// offer. Called once a frame outside any pass, after the sky has drawn (scene::end).
void update(gfx::CommandList& cmd);

// Prefilters `source`, a cube of kCaptureFormat, kCaptureSize and kCaptureMips levels with every
// level filled, into the environment and makes it ready. Used by update() and by the lighting check.
bool filter(gfx::CommandList& cmd, gfx::Texture source);

// The environment forgets its contents: until the next capture there is no ambient light.
void invalidate();

// The captured environment's irradiance on a surface facing straight up, divided by pi, as luminance
// in the source's units: the radiance a white Lambert floor reflects from one unit of environment
// intensity. Read back from the SH of the first capture after invalidate(), a few frames after it,
// and kept until the next invalidate(); 0 before that.
float skyUp();

// Fills `frame.environment` and `frame.params` with the environment's state.
void describe(gpu::LightFrame& frame);

// Makes the targets, samplers and pipelines and the DFG table, then runs the lighting check once
// (Light/Check.cpp), which aborts the client if the shading does not match its reference. Called
// with the scene's (scene::prepare); later calls do nothing until release().
void prepare();

// Destroys the targets and the table and forgets the capture; prepare() makes them again. Called
// when the D3D9 stand-in's device is destroyed (scene::release).
void release();

} // namespace light
} // namespace rendvk

#endif // RENDVK_LIGHT_LIGHT_H
