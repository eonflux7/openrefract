// rend-rewrite M6.8: the fog and the end of the view's range.
//
// The fog is an exponential height fog: an extinction at a reference height that falls by e every
// 1 / falloff metres above it and rises below it, starting at a distance from the viewer, with a
// colour and a lobe of the sun's colour towards the sun. Every forward surface takes it through the
// frame's air (Shaders/frame.slang), the water through its form for seen-through surfaces, and the
// sky in a band above the horizon (Shaders/sky.slang). The view's range ends in full fog: the
// transmittance is scaled to 0 over the range's last part (kWindowStart), so nothing pops where the
// culling stops, whatever the fog's density at the viewer's height. Shaders/fog.slang holds the GPU side.
//
// Native (README, Rules): no D3D, engine or retail type appears here; the retail layer converts the
// level's fog into a Medium each frame (Adapter/Fog.cpp). Not thread-safe; the renderer's thread
// only. Design: docs/subsystems/renderer/ (M6.8).
#ifndef RENDVK_FOG_FOG_H
#define RENDVK_FOG_FOG_H

#include "Blocks.h"

namespace rendvk {
namespace fog {

// Where the range's window starts, as a share of the range: from there the transmittance is eased
// to 0 at the range.
constexpr float kWindowStart = 0.85f;
// The sine of the elevation over which the sky eases from full fog at the horizon to its own colour
// (about 10 degrees; owner decision, M6.8).
constexpr float kHorizonBand = 0.17f;

// One medium: what the fog is, in world units.
struct Medium
{
    float extinction = 0.0f;       // per metre at the reference height; 0: no fog
    float start = 0.0f;            // metres from the viewer before which nothing is lost
    float referenceHeight = 0.0f;  // world y
    float falloff = 0.0f;          // per metre; 0: the same extinction at every height
    float colour[3] = {};          // linear, in the environment's units (Fog/Blocks.h)
    float sunStrength = 0.0f;      // the sun's lobe at its peak, as a share of the colour's luminance
    float sunSharpness = 8.0f;     // the power of the cosine to the sun
};

// The extinction and start distance that make a horizontal ray at the reference height lose half its
// light at `half` metres and nine tenths at `tenth` (above `half`), written into `m`. Where that
// needs a start before the viewer, the start is 0 and only `tenth` is matched; returns false then.
// Leaves the other fields as they are.
bool fitDepths(float half, float tenth, Medium& m);

// The share of light that reaches a viewer at height `eyeY` from `distance` metres along a unit
// direction whose y is `dirY`, without the range's window (Shaders/fog.slang, the same integral).
float transmittance(const Medium& m, float eyeY, float dirY, float distance);

// The frame's medium, set by the retail layer before the scene begins; clear() removes it.
void set(const Medium& m);
void clear();

// The frame's block for a view whose range is `range` metres (0: no window), with the sun travelling
// along `sunDirection` (zero: no sun) at `sunIlluminance` lux. Without a medium, or with
// BF2_REND_VK_FOG=off, the block is empty: no fog and no window.
gpu::FogFrame frame(float range, const float sunDirection[3], const float sunIlluminance[3]);

} // namespace fog
} // namespace rendvk

#endif // RENDVK_FOG_FOG_H
