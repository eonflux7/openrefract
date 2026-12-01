// rend-rewrite M6.5: depth views, the scene drawn into views other than the camera's.
//
// A depth view is a camera of its own (a scene::View, orthographic or perspective, reverse-Z) and a
// depth target: each frame the GPU scene's culling pass runs for it after the camera's
// (GpuScene/GpuScene.h, DepthView), the ground's quadtree is selected for it (Ground/Ground.h), and
// before the scene pass opens one depth pass per view draws both into its target, with the cut-out
// surfaces alpha-tested and the dithered fades kept (Scene.h, kDepthViewPass). The range, the fades
// and the levels of detail stay the camera's in every view: a view adds what its frustum holds, in
// the form the camera sees it. The scatter's plants are generated around the camera in every
// direction (Scatter/Scatter.h), so a view near the camera finds them.
//
// The views are their owner's: it sets them each frame (set) with targets it made, and samples the
// targets after the scene has begun. The sun's cascades (Shadow/Shadow.h, M6.6) are one owner.
//
// Two checks, both off unless asked for:
// - BF2_REND_VK_DEPTH_TEST=<metres>[:down] adds a test view when no owner set any: orthographic,
//   along the sun's direction (straight down with ":down", which sees what the sun's own shadows
//   hide), a square of that side (200 m for a value under 10) centred on the camera, into a 2048 by
//   2048 target of its own.
// - BF2_REND_VK_DEPTH_DEBUG=<view>[:<zoom>] draws that view's depth (0 for any other value) as an
//   inset in the lower right of the swapchain after the anti-aliasing, its middle 1 / zoom of it
//   (zoom 1 by default): brighter nearer the view than its centre, shaded by the depth's slope, dark
//   blue where nothing was drawn.
//
// Native (README, Rules): nothing here knows retail. Not thread-safe: the render thread only.
#ifndef RENDVK_SCENE_DEPTHVIEWS_H
#define RENDVK_SCENE_DEPTHVIEWS_H

#include "../Gfx/Device.h"
#include "../GpuScene/GpuScene.h"
#include "Scene.h"

#include <cstdint>

namespace rendvk {
namespace depthview {

struct ViewDesc
{
    // The view's camera and what it draws (GpuScene.h): its frustum, its cull size and level scales,
    // and whether it draws only what casts shadows.
    gpuscene::DepthView scene;
    // A 2D depth texture of Scene.h's kDepthViewFormat made with depthTarget and sampled, or (M6.6)
    // one layer of such an array; the pass covers it whole and clears it to the far plane (0) first.
    gfx::Texture target;
    uint32_t layer = 0;
    const char* name = "depth view";  // the pass's name in the timings; a string literal
};

// Sets the depth views (copied, at most scene::kMaxDepthViews) of the next scene (scene::begin),
// which takes them: an owner sets them every frame.
void set(const ViewDesc* views, uint32_t count);

// The frame's views: valid between scene::begin and scene::end.
uint32_t count();
const ViewDesc* views();

// Called by scene::begin before the GPU scene's culling pass: adds the test view when it is on and no
// owner set any, and hands the views to the GPU scene. `camera` is the frame's camera, `sun` the
// direction the sun's light travels (zero for none).
void beginFrame(const scene::View& camera, const float sun[3]);

// Called by scene::begin outside a pass, after the culling pass and the ground's selection: one
// depth pass per view, the GPU scene's draws and the ground into its target.
void draw(gfx::CommandList& cmd);

// Called by scene::end after the anti-aliasing: the debug inset, when it is on.
void endFrame(gfx::CommandList& cmd);

// Makes the debug pipeline (scene::prepare) and destroys the test target (scene::release).
void prepare();
void release();

} // namespace depthview
} // namespace rendvk

#endif // RENDVK_SCENE_DEPTHVIEWS_H
