// rend-rewrite M6.9: glare sprites, the glow a bright light leaves around itself in the eye or a lens.
//
// A sprite is a textured square facing the camera at a world point, or in a direction at infinity
// (the sun), added over the scene. Its visibility is found on the GPU: each frame a compute pass
// takes kGlareSamples samples of the last frame's depth in a disc around the sprite's centre, the
// share of them that see past it (for a sprite at infinity: that see the sky), and moves the
// sprite's visibility towards that share with its time constant. Nothing is read back. A sample is
// visible where the depth lies beyond the sprite's centre pulled one disc radius towards the camera,
// so the light's own housing does not hide it; samples outside the view are left out, and a sprite
// with none in it is hidden.
//
// The sprites draw in one instanced draw into the scene pass, after the blended draws: additive,
// without a depth test (their visibility is the occlusion), scaled by the visibility and an optional
// fade by their angle from the view's axis, and through the air (Shaders/frame.slang, air) as an
// additive draw; a sprite at infinity takes the sky's horizon band (Shaders/fog.slang). A sprite
// beyond the view's range does not draw.
//
// The CPU hands over changes only (add, set, setShown, remove). A sprite may name a GPU scene
// instance as its owner: it then draws only while that instance is alive, shown and in the world
// layer. No D3D or engine type appears here, and nothing here knows retail content (README, Rules).
// Design: docs/subsystems/renderer/ (M6.9).
#ifndef RENDVK_GLARE_GLARE_H
#define RENDVK_GLARE_GLARE_H

#include "Blocks.h"

#include "../Gfx/Device.h"
#include "../GpuScene/GpuScene.h"
#include "../Scene/Scene.h"

#include <cstdint>

namespace rendvk {
namespace glare {

constexpr uint32_t kCapacity = 1024;

struct SpriteId
{
    uint32_t index = 0;
    uint32_t generation = 0;  // 0 only for the null handle
    explicit operator bool() const { return generation != 0; }
};

struct Desc
{
    // A world point, or (atInfinity) the direction from the viewer towards the sprite, which is
    // normalised.
    bool atInfinity = false;
    float position[3] = {0.0f, 0.0f, 0.0f};
    // Half the sprite's side in metres; at infinity the tangent of half the angle it spans.
    float halfSize = 1.0f;
    // The radius of the disc its visibility is measured over, in the units of halfSize.
    float testRadius = 0.1f;
    // The texture, read through its sRGB view; its alpha is not read.
    gfx::Texture texture;
    // The luminance in cd/m2 per unit of the texture's linear colour.
    float colour[3] = {1.0f, 1.0f, 1.0f};
    // The fade by the angle between the view's axis and the sprite: saturate((cos + angleFadeOffset)
    // * angleFadeScale); a scale of 0 does not fade it.
    float angleFadeScale = 0.0f;
    float angleFadeOffset = 0.0f;
    // How fast the visibility follows what the samples see: its time constant in seconds.
    float fadeTime = 0.1f;
    // An optional owner: the sprite draws only while it is alive, shown and in the world layer.
    gpuscene::InstanceId owner;
};

// Adds a sprite, shown, with a visibility of 0 that rises over its fade time. Returns the null
// handle, after logging why, when every slot is taken.
SpriteId add(const Desc& desc);
// Replaces a live sprite's description; the visibility is kept. Compared with what it holds, so
// only a change is uploaded.
void set(SpriteId sprite, const Desc& desc);
// A hidden sprite keeps its slot and its visibility and draws again when shown.
void setShown(SpriteId sprite, bool shown);
void remove(SpriteId sprite);
bool alive(SpriteId sprite);

// Advances the sprites' clock by `seconds`, the step their visibility takes next frame.
void advance(float seconds);

// The visibility pass, outside a pass on `cmd`, with the scene's camera `view`, before the scene pass
// opens (scene::begin): picks the sprites that draw, uploads the changes, and measures them against
// the last frame's depth (scene::previousDepth). Without one, the visibilities are kept.
void update(gfx::CommandList& cmd, const scene::View& view);

// Draws the sprites update() picked into the scene pass open on `cmd`, with the scene's frame
// constants. Changes made since update() reach the GPU before the frame runs, so a sprite set
// between them draws as set.
void draw(gfx::CommandList& cmd);

// Makes the pipelines and buffers. Called with the scene's (scene::prepare).
void prepare();
// Drops the GPU buffers; the sprites stay and are uploaded again, their visibility from 0. Called
// with the scene's.
void release();

struct Stats
{
    uint32_t live = 0;
    uint32_t drawn = 0;  // in the last update()
};
Stats stats();

} // namespace glare
} // namespace rendvk

#endif // RENDVK_GLARE_GLARE_H
