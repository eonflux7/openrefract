// rend-rewrite M5.4: the wind's frame block, written once for C++ and Slang (Gfx/ShaderShared.h
// gives the rules).
//
// C++ includes it (Wind/Wind.h); Shaders/wind.slang includes it into its module. The scene puts two
// in its frame constants (Shaders/frame.slang): this frame's wind and the last frame's, so a pass
// that needs a vertex's motion bends it twice. Native (README, Rules). Design: docs/subsystems/renderer/
// (M5.4, M5 decision 13).
#ifndef RENDVK_WIND_BLOCKS_H
#define RENDVK_WIND_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace wind {
namespace gpu {
using ::rendvk::gpu::float4;
#endif

// One frame's wind over the whole world. A vertex with a wind weight (mesh::Usage::foliage) bends
// about its instance's origin along the wind, by its bend weight times the strength, the gust and
// the sway; and flutters along its normal by its flutter weight times the strength and the gust
// (Shaders/wind.slang gives the formulas).
RVK_PUBLIC struct WindState
{
    // xy: the direction the wind blows towards, world x and z, unit length (0, 0: no wind); z: the
    // strength, which multiplies the vertex weights (metres per unit); w: the time in seconds,
    // wrapped (Wind.h)
    RVK_PUBLIC float4 direction;
    // x: the gusts' strength, the share by which they raise and lower the strength (0..1); y: their
    // size in metres; z: the speed they travel with the wind, metres per second; w unused
    RVK_PUBLIC float4 gust;
    // x: the sway, the share of the bend that oscillates (0..1); y: its frequency in hertz; z: the
    // flutter's frequency in hertz; w unused
    RVK_PUBLIC float4 motion;
};

#ifdef __cplusplus
static_assert(sizeof(WindState) == 3 * 16, "WindState is 3 rows");
} // namespace gpu
} // namespace wind
} // namespace rendvk
#endif

#endif // RENDVK_WIND_BLOCKS_H
