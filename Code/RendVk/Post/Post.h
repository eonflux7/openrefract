// rend-rewrite M6.10: the picture after the scene: the bloom, the screen effects and the tonemap.
//
// The scene ends as linear, pre-exposed light (Light/Blocks.h) that the anti-aliasing has resolved.
// From there:
//
// - The bloom: a chain of levels at half the scene's size and below, each made from the one above
//   by a 13-tap filter (the first with each group of taps weighted against its brightness, so a lone
//   bright pixel does not flicker), then added back up level by level with a 3x3 tent. What reaches
//   the top level is a wide, soft copy of the light, mixed in at a small share before the tonemap:
//   a lerp, so no light is added, only spread.
// - The concussion, on the light: the chain's blurred levels mixed in more towards the screen's
//   edges, a slight double image that drifts, colour drained and a darkening vignette, all by one
//   strength from 0 to 1. One frame only: nothing is kept between frames, so the temporal
//   anti-aliasing's history stays the scene's.
// - The tonemap: AgX, with a look (slope, offset, power and saturation in AgX's curve space), into
//   the display's sRGB encoding.
// - The camera feed, on the picture: after the tonemap and the anti-aliasing, before the 2D halves
//   draw over it. A monochrome picture with a tint, grain made in the shader, scanlines, a horizontal
//   tear that rolls down the screen in bands, dropout lines, a slight barrel and a vignette. When it
//   is on, what would have been written into the swapchain is written into a target of the
//   swapchain's format, and the feed writes the swapchain from it; when it is off it costs nothing.
//
// Both screen effects are set each frame and are off until set; nothing here knows retail content
// (README, Rules). Design: docs/subsystems/renderer/ (M6.10).
#ifndef RENDVK_POST_POST_H
#define RENDVK_POST_POST_H

#include "../Gfx/Device.h"

#include <cstdint>

namespace rendvk {
namespace post {

// The camera feed's settings.
struct Feed
{
    float strength = 0.0f;                 // 0 off, 1 the whole picture
    float tint[3] = {1.0f, 1.0f, 1.0f};    // the display's colour for white
    float noise = 0.0f;                    // 0 to 1: grain and dropout beyond the feed's own
    float bands = 3.5f;                    // tear bands over the screen's height
    float roll = 0.1f;                     // the bands' speed, in bands per second
    float tear = 0.5f;                     // the tear's size: 1 moves a line by up to 6 % of the width
    float floor = 0.0f;                    // 0 to 1: the display level of black
};

// The tonemap's look, applied in AgX's curve space: (x * slope + offset) ^ power, then the
// saturation about the luminance.
struct Look
{
    float slope = 1.0f;
    float offset = 0.0f;
    float power = 1.0f;
    float saturation = 1.0f;
};

// This frame's concussion strength, 0 to 1 (0 off). Set each frame; end() returns it to 0.
void setConcussion(float strength);

// This frame's camera feed (a strength of 0 is off). Set each frame; end() turns it off.
void setFeed(const Feed& feed);

// The bloom's share, 0 to 1. The start value is kBloomShare, or BF2_REND_VK_BLOOM.
void setBloom(float share);
float bloom();

// The tonemap's look. The start value is kLook, or BF2_REND_VK_LOOK ("slope,offset,power,saturation").
void setLook(const Look& look);
const Look& look();

// Before the tonemap: the target the passes after the scene (the tonemap, or SMAA and the
// sharpening after it) write instead of the swapchain, null for the swapchain itself: the feed's
// input while the feed is on and could be made. `width` and `height` are the swapchain's.
gfx::Texture output(uint32_t width, uint32_t height);

// Runs the bloom chain on `scene` (the resolved light, `width` by `height`) and the tonemap with the
// concussion into `target` (the swapchain when null), outside a pass. False if the tonemap could not
// draw (logged by the graphics layer).
bool tonemap(gfx::CommandList& cmd, gfx::Texture scene, uint32_t width, uint32_t height, gfx::Texture target);

// After the anti-aliasing: the camera feed from output() into the swapchain, if it is on; then the
// frame's effects are cleared. Outside a pass.
void end(gfx::CommandList& cmd);

// Makes the pipelines and samplers once the device exists; later calls do nothing.
void prepare();

// Drops the targets before the device goes; the next frame makes them again.
void release();

} // namespace post
} // namespace rendvk

#endif // RENDVK_POST_POST_H
