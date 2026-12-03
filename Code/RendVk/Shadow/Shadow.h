// rend-rewrite M6.6: the sun's cascaded shadow maps.
//
// The cascades split the camera's view along its depth out to a reach, by the practical scheme (a
// blend of logarithmic and even splits). Each is an orthographic view along the sun around the
// bounding sphere of its slice of the view frustum, snapped to whole texels in a basis that does not
// turn with the camera, so a cascade holds still as the camera moves and turns; only a change of the
// field of view changes its size. Each reaches far up the sun (the camera's range, or further when
// the highest ground would stand beyond it, Dalian Plant's mountains under its low sun), so casters
// outside the slice whose shadows fall into it are drawn. They are drawn every frame as depth views
// (Scene/DepthViews.h), every caster, into the layers of one D32F array.
//
// What reads them is the shadow function (Shaders/shadow.slang, through frame.slang's
// sunVisibility): it picks the finest cascade that holds a point, offsets the point along its normal,
// widens the filter by the penumbra the sun's size gives (a blocker search) and blends to the next
// cascade at a cascade's edge, and to the receiver's baked visibility over a band before the reach.
//
// The quality sets the count, size and reach (Quality): the dynamic shadows video option
// (Adapter/VideoOptions.cpp), or BF2_REND_VK_SHADOWS=off|low|medium|high, which pins it (high until
// either sets it). Checks:
// BF2_REND_VK_SHADOW_DEBUG=1 tints every surface by the cascade it reads (red, green, blue, yellow;
// unchanged where the baked visibility is read); BF2_REND_VK_SHADOW_SPLIT=<0..1> sets the split
// scheme's share of logarithmic splits (0.8 by default); BF2_REND_VK_SHADOW_BIAS=<slope> the
// rasterised slope bias (Scene.h, depthViewBiasSlope). M6.5's BF2_REND_VK_DEPTH_DEBUG=<cascade> shows
// a cascade's depth.
//
// Native (README, Rules): nothing here knows retail. Not thread-safe: the render thread only. Design:
// docs/subsystems/renderer/ (M6.6).
#ifndef RENDVK_SHADOW_SHADOW_H
#define RENDVK_SHADOW_SHADOW_H

#include "../Scene/Scene.h"
#include "Blocks.h"

#include <cstdint>

namespace rendvk {
namespace shadow {

enum class Quality : uint8_t
{
    off,     // no cascades: the receivers' baked visibility everywhere, moving objects cast nothing
    low,     // 3 cascades of 1024 squared to 150 m
    medium,  // 4 of 1536 squared to 175 m
    high,    // 4 of 2048 squared to 200 m
};

// Sets the quality from the next frame; the cascade array is made again when its size changes.
void setQuality(Quality quality);
Quality quality();

// Called by scene::begin before the depth views begin: fits the cascades to `camera` for the sun
// travelling along `sun` (zero: no sun, no cascades), hands them to the depth views and fills `out`
// for the frame constants. `out` says no cascades when there is no sun, no device or the quality is
// off.
void beginFrame(const scene::View& camera, const float sun[3], gpu::ShadowFrame& out);

// Destroys the cascade array (scene::release).
void release();

} // namespace shadow
} // namespace rendvk

#endif // RENDVK_SHADOW_SHADOW_H
