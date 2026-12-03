// rend-rewrite M6.7: point and spot lights, clustered on the froxel grid, with cube shadows.
//
// Each frame the owner hands over the frame's lights (submit). Every light lights every surface at
// runtime (Shaders/locallight.slang): a physical model (inverse-square falloff from a sphere,
// windowed to zero at the light's range; a smooth spot cone; the sun's BRDF, Shaders/lighting.slang)
// in candela. The lights near enough to matter are listed, 512 at most, nearest first, uploaded from
// the CPU and binned into the camera's froxel grid like the decals (Froxel/Froxel.h); a point walks
// the lights of its cell. A light marked as a baked fallback stands in for light the surfaces also
// hold baked: it is listed while its sphere reaches within the fade distance of the camera, and each
// point weights it by a fade from its own distance and the baked light by the complement, so there is
// no gap and no double light at the seam.
//
// Shadows: a cube of faces around a light (one face for a spot of 90 degrees or less), each a
// perspective view from the light drawn into a slot of a D32F atlas with a guard band, so the filter
// never crosses a face's edge. The faces are local views of the GPU scene (GpuScene/GpuScene.h): all
// of a frame's faces are culled by one dispatch and drawn in one pass per atlas, the light's position
// choosing the level of detail; no ground is drawn into them. A light whose shadow is cached keeps
// its faces of the settled casters in the cached atlas: drawn when it comes within the ring distance
// (it is listed only once they are ready), from a per-frame budget of first draws, nearest first (a
// camera cut draws the whole ring at once); a settled caster that moves, hides or goes away has the
// faces its sphere touches drawn again, and again once it settles. A face that a mover touches this
// frame gets a live slot in the live atlas: its cached slot copied in, the movers drawn over it. A
// light with a live shadow has no cache: all its faces are drawn into live slots every frame. Live
// slots come from one per-frame budget, by the lights' priority, then nearest first; past it a cached
// light shades with its cached faces and a live one unshadowed.
//
// Per quality (the dynamic light video option, Adapter/VideoOptions.cpp, which never picks ultra;
// BF2_REND_VK_LIGHTS=low|medium|high|ultra pins it; high until either sets it): low lists no light (the baked light everywhere); medium, 64-texel faces, lights
// that are not baked fallbacks to 100 m, a 2048 squared atlas, 8 live faces a frame; high, 128-texel
// faces, 200 m, 4096 by 2048, 24; ultra, 128-texel faces, the camera's range, 4096 squared, 48.
// Checks: BF2_REND_VK_LIGHTS_DEBUG=atlas draws the cached atlas (and the live one beside it) as an
// inset in the lower left; =cells tints every surface by the lights its cell holds (blue few, red
// many).
//
// Native (README, Rules): nothing here knows retail. Not thread-safe: the render thread only. Design:
// docs/subsystems/renderer/ (M6.7).
#ifndef RENDVK_LIGHTS_LIGHTS_H
#define RENDVK_LIGHTS_LIGHTS_H

#include "Blocks.h"

#include "../Froxel/Blocks.h"
#include "../GpuScene/GpuScene.h"
#include "../Scene/Scene.h"

#include <cstdint>

namespace rendvk {
namespace lights {

enum class Quality : uint8_t
{
    low,
    medium,
    high,
    ultra,
};

void setQuality(Quality quality);
Quality quality();

// How a light's shadow is drawn.
enum class Shadow : uint8_t
{
    none,    // unshadowed
    cached,  // the settled casters cached, movers drawn over a copy
    live,    // every caster drawn every frame, no cache
};

struct Desc
{
    // The light's identity from frame to frame, for its cached faces; unique among a frame's lights.
    uint64_t key = 0;
    float position[3] = {0.0f, 0.0f, 0.0f};
    float range = 0.0f;                           // metres; its light is windowed to 0 there
    float intensity[3] = {0.0f, 0.0f, 0.0f};      // candela, linear Rec. 709
    float sourceRadius = 0.05f;                   // metres
    // A spot lights the cone around `direction` (the way its light travels, unit length): whole
    // within `innerAngle` of it, fading to nothing at `outerAngle` (half angles, radians).
    bool spot = false;
    float direction[3] = {0.0f, -1.0f, 0.0f};
    float innerAngle = 0.0f;
    float outerAngle = 0.0f;
    // A stand-in for light the surfaces hold baked: listed within the fade distance only, and weighted
    // against the baked light per point.
    bool bakedFallback = false;
    Shadow shadow = Shadow::cached;
    // Its live slots' priority, lower first; nearer first among equals.
    uint8_t priority = 3;
    // Instances left out of its faces (the light's own carrier).
    gpuscene::InstanceId excluded[gpuscene::kLocalExcluded];
};

// The frame's lights (copied); the next scene takes them. An owner hands over its lights every frame.
void submit(const Desc* lights, uint32_t count);

// Called by scene::begin before the GPU scene's culling pass: picks the frame's lights for `camera`
// (`planes` its frustum) drawn into a target of `width` by `height`, plans their faces (hands the
// GPU scene its local views), uploads the lights and fills `out` but for the grid's list. `cell` is the
// camera's world-to-clip matrix as the frame constants hold it (columns, Vulkan's clip space), `depthRow`
// its view depth's row, `grid` its froxel grid.
void beginFrame(const scene::View& camera, uint32_t width, uint32_t height, const float cell[4][4],
                const float depthRow[4], const froxel::gpu::FroxelGrid& grid, gpu::LocalLightFrame& out);

// The lights beginFrame listed, the rows of LocalLightFrame::refs from its offset.
uint32_t listedCount();

// Called by scene::begin outside a pass after the GPU scene's culling pass, with the frame constants
// written: bins the listed lights into the grid of `frame`.
void bin(gfx::CommandList& cmd, const scene::FrameRef& frame, const froxel::gpu::FroxelGrid& grid);

// Called by scene::begin outside a pass before the scene pass: draws the frame's faces into the
// atlases.
void draw(gfx::CommandList& cmd);

// Measures a light (a check, M6.7): a frame later the GPU's shading evaluates the luminance of a white
// Lambert surface facing `light` at `distance`, unshadowed; when it is read back (a few frames later)
// it is logged with `label` beside `expected` (cd/m2, the green channel) and their ratio. Measurements
// queue; at most 16 run a frame.
void measure(const Desc& light, float distance, const char* label, float expected);

// Called by scene::end after the anti-aliasing: the atlas inset, when it is on.
void endFrame(gfx::CommandList& cmd);

// Makes the pipelines (scene::prepare); destroys the atlases and forgets the caches (scene::release).
void prepare();
void release();

} // namespace lights
} // namespace rendvk

#endif // RENDVK_LIGHTS_LIGHTS_H
