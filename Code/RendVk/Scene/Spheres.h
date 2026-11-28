// rend-rewrite M3.4: the material spheres, a debug view of the shading. With BF2_REND_VK_SPHERES=1
// the scene draws two rows of spheres five metres in front of the camera, following it: a white
// dielectric above and gold below, perceptual roughness 0 to 1 from left to right, as standard-
// surface instances lit by the frame's sun and environment (Shaders/spheres.slang). Native.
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

// Draws the spheres into the scene pass open on `cmd`; nothing unless prepared.
void draw(gfx::CommandList& cmd, const View& view, FrameRef frame);

// Destroys the instances (scene::release); prepare() makes them again.
void release();

} // namespace spheres
} // namespace scene
} // namespace rendvk

#endif // RENDVK_SCENE_SPHERES_H
