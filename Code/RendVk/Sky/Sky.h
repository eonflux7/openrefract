// rend-rewrite M2.10: the sky dome on the GPU.
//
// The dome is the sky template's static mesh geometry (mesh::Geometry, loaded into the pool with
// every static template, M2.6), drawn once a frame into the scene after the opaque world, where
// retail draws it (SkyDome::onRenderPathNotification; the Vulkan version is
// Sky/SkyDomeDraw.inc). Retail's techniques are modes of one shader (Shaders/sky.slang) with
// retail's formulas: the sky texture, one or two scrolling cloud layers faded out with the
// distance, the lit variants and the underwater fog colour. Since M6.8 the dome takes the fog in a
// band above the horizon (Fog/Fog.h), but under water.
//
// Depth: retail projects the dome with a far plane of 2500 and tests it against the world's depth,
// so it covers what nothing nearer drew. Here the dome is placed on the far plane (depth 0 in
// reverse-Z), tested and not written: it fills exactly the pixels the world left empty, whatever
// its size. No D3D or engine type appears here. Design: docs/subsystems/renderer/ (M2.10, M3.4).
#ifndef RENDVK_SKY_SKY_H
#define RENDVK_SKY_SKY_H

#include "../Gfx/Device.h"
#include "../Mesh/Mesh.h"

#include <cstdint>

namespace rendvk {
namespace sky {

// Retail's techniques (SkyDome.fx).
enum class Mode : uint32_t
{
    noClouds = 0,    // SkyDomeNV3xNoClouds, SkyDomeNV3xNoCloudsLit
    clouds = 1,      // SkyDomeNV3x, SkyDomeNV3xLit
    dualClouds = 2,  // SkyDomeNV3xDualClouds
    underWater = 3,  // SkyDomeUnderWater: the fog colour
};

// One frame of the dome, filled by the Vulkan SkyDome::onRenderPathNotification.
struct Frame
{
    const mesh::Geometry* geometry = nullptr;
    uint32_t indexCount = 0;      // from index 0, base vertex 0, as retail draws the dome
    bool strip = false;
    // The dome's object space to view space, a D3D9 row-vector matrix: retail's world matrix before
    // its projection (the dome's rotation, scale and position, then the camera's rotation only).
    float domeToView[16] = {};
    // The same before the camera's rotation: the dome in world space around the camera, for the
    // environment's capture (M3.4).
    float domeToWorld[16] = {};
    Mode mode = Mode::noClouds;
    float lightingBlend = 0.0f;   // the lit techniques' blend; 0 for the others
    float lightingColour[3] = {};
    gfx::Texture skyTexture;
    gfx::Texture cloudTexture;
    gfx::Texture cloudTexture2;
    float texOffset[2] = {};      // the cloud layers' scroll offsets
    float texOffset2[2] = {};
    float cloudLerp[2] = {};      // the dual layers' weights
    float cloudFade[2] = {};      // where the clouds start to fade out, and over what distance
    float fogColour[3] = {};      // the underwater colour
};

// Draws the dome into the scene pass open on `cmd`, with the scene's projection (scene::view()), in
// the scene's light units: its linear colour times the environment's intensity and the exposure
// (scene::light()). Offers the dome to the environment as its capture source (Light/Light.h), so the
// ambient light is captured from it when it first draws and whenever its textures or mode change;
// the cloud layers' scrolling does not capture again.
void draw(gfx::CommandList& cmd, const Frame& frame);

// Makes the pipelines and samplers. Called with the scene's (scene::prepare); later calls do
// nothing.
void prepare();

} // namespace sky
} // namespace rendvk

#endif // RENDVK_SKY_SKY_H
