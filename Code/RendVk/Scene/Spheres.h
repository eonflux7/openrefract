// rend-rewrite M3.4, M5.4: the material spheres, a debug view of the shading. With
// BF2_REND_VK_SPHERES=1 the scene draws two rows of spheres five metres in front of the camera,
// following it: a white dielectric above and gold below, perceptual roughness 0 to 1 from left to
// right, as standard-surface instances lit by the frame's sun and environment
// (Shaders/spheres.slang).
//
// Since M5.4 a test plant stands on either side of them, following the camera too: three crossed,
// cut-out leaf cards with the foliage surface, drawn through the GPU scene (its cut-out prepass and
// shading, wind weights rising with height, a vertex occlusion darker at the root), so it shows the
// foliage surface lit front and back, its cut-out coverage over distance (the leaf texture's mips
// are box-filtered and then kept covered by Texture/Coverage.h) and the wind. Native.
#ifndef RENDVK_SCENE_SPHERES_H
#define RENDVK_SCENE_SPHERES_H

#include "../Gfx/Device.h"
#include "Scene.h"

namespace rendvk {
namespace scene {
namespace spheres {

// Makes the pipeline and the instances if BF2_REND_VK_SPHERES is set. Called with the scene's
// prepare, after the material system's.
void prepare();

// Places the test plants in front of the camera of `view`, before the GPU scene culls (scene::begin);
// on its first call with the spheres on, it makes their mesh. Nothing unless prepared.
void update(const View& view);

// Draws the spheres into the scene pass open on `cmd`; nothing unless prepared.
void draw(gfx::CommandList& cmd, const View& view, FrameRef frame);

// Destroys the instances (scene::release); prepare() makes them again.
void release();

} // namespace spheres
} // namespace scene
} // namespace rendvk

#endif // RENDVK_SCENE_SPHERES_H
