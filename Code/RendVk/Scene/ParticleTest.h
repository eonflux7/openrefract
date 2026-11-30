// rend-rewrite M5.9: the particles' test scene, a debug view of the native particles. With
// BF2_REND_VK_PARTICLE_TEST=<n> (n multiplies every spawn; 1 for the plain scene) the scene places a
// row of native emitters 14 metres ahead of the camera, on the ground below it (1.6 m below the
// camera), and keeps them there until the camera moves more than 60 m away or jumps more than 15 m in
// a frame (a spawn), when the row moves to the camera again. From left to right:
// - smoke: a rate, a sphere, buoyancy and drag towards the wind, size, opacity and spin curves, lit
//   with volume, softened where it meets the ground;
// - sparks: bursts in a cone, gravity, velocity-aligned, additive and emissive, bouncing off the
//   opaque depth;
// - a trail: spawned by the distance its instance moves round a circle, drawn as a ribbon;
// - frames: a 4 x 4 atlas played over the life, a colour curve, blended;
// - ripples: oriented quads on a disc, held to a plane just above the ground, growing and fading;
// - dust: small particles drifting with the wind;
// - rain onto a plane: particles falling onto a plane 1.5 m above the ground, retired where they meet it;
// - debris: mesh particles (cubes) in bursts, spinning, bouncing off the depth, fading out (blended);
// - a second smoke column nearer the camera, in front of a blended glass pane (a GPU-scene mesh)
//   that stands 4 m nearer than the row across its left half, so the sort shows particles before
//   and behind the pane;
// - a first-person glow in the overlay layer, in the camera's space, below and right of the view.
// Native.
#ifndef RENDVK_SCENE_PARTICLETEST_H
#define RENDVK_SCENE_PARTICLETEST_H

#include "Scene.h"

namespace rendvk {
namespace scene {
namespace particletest {

// Reads BF2_REND_VK_PARTICLE_TEST. Called with the scene's prepare.
void prepare();

// Places the test emitters for the camera of `view` (making them on the first call), before the
// particles' update (scene::begin). Nothing unless prepared.
void update(const View& view);

// Removes the emitters, meshes and textures (scene::release); prepare() makes them again.
void release();

} // namespace particletest
} // namespace scene
} // namespace rendvk

#endif // RENDVK_SCENE_PARTICLETEST_H
