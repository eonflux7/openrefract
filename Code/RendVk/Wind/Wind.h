// rend-rewrite M5.4: the wind that sways foliage.
//
// One wind over the whole world, from native settings only (M5 decision 13; retail's WindManager
// is not read): a direction, a strength, gusts that travel with the wind, a sway and a flutter. Each
// frame the scene asks for this frame's state and keeps the last one's (frame()), and puts both in
// its frame constants; meshes with wind weights bend in the shared vertex pull
// (Shaders/meshscene.slang, meshVertex) through Shaders/wind.slang.
//
// The time runs on the steady clock and wraps every kWrapSeconds, where the gusts and the sway jump
// once. BF2_REND_VK_WIND overrides the settings for tuning: "off", or up to six numbers separated
// by commas, the strength, the direction in degrees, the gusts' strength, the sway, and the sway's
// and the flutter's frequencies; and
// BF2_REND_VK_WIND_TIME=<seconds> holds the time still, for captures that must repeat;
// BF2_REND_VK_WIND_STEP=<seconds> advances it by that much each frame instead of by the clock (from
// BF2_REND_VK_WIND_TIME, or 0), so frames that captures slow down still move as frames at a steady
// rate do (0.01: 100 frames a second). Not thread-safe; the renderer's thread only. Native (README, Rules). Design: docs/subsystems/renderer/ (M5.4).
#ifndef RENDVK_WIND_WIND_H
#define RENDVK_WIND_WIND_H

#include "Blocks.h"

namespace rendvk {
namespace wind {

constexpr double kWrapSeconds = 4096.0;

struct Settings
{
    // Degrees from world +x towards +z: the direction the wind blows towards.
    float direction = 30.0f;
    // Multiplies the vertex weights: a vertex with bend weight w moves about w * strength metres
    // before the gusts and the sway. 0: no wind.
    float strength = 1.0f;
    float gustStrength = 0.5f;  // 0..1
    float gustSize = 40.0f;     // metres
    float gustSpeed = 6.0f;     // metres per second
    float sway = 0.35f;         // 0..1
    float swayFrequency = 0.4f;     // hertz
    float flutterFrequency = 1.0f;  // hertz
};

// The settings in use: the defaults above, BF2_REND_VK_WIND applied once on the first call, then
// whatever set() gave.
const Settings& settings();
void set(const Settings& settings);

// This frame's wind and the last frame's (the same on the first frame). Called once per frame by
// the scene; a second call in a frame advances the time again.
void frame(gpu::WindState& current, gpu::WindState& previous);

// The state of `settings` at time `seconds` (wrapped): what frame() gives, for checks.
gpu::WindState state(const Settings& settings, double seconds);

} // namespace wind
} // namespace rendvk

#endif // RENDVK_WIND_WIND_H
