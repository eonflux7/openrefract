// rend-rewrite M5.11: water.
//
// One wave simulation per level and any number of horizontal water surfaces drawn with it:
//
// - **The waves.** An ocean spectrum (Phillips, from the wind's speed and direction, scaled so that
//   its mean square slope is Cox and Munk's for that wind) split into kWaterCascades bands, each
//   simulated on a 128 x 128 grid over a square of its own size (sizes in ratios that do not tile
//   together). Each frame that draws water, compute passes (Shaders/watersim.slang) turn the
//   spectrum at the water's time into each cascade's slopes by inverse FFTs and write a texture per
//   cascade with mips: the mean slope along x and z, the mean square slope (so the mips filter the
//   slopes' spread linearly and distant water gets rougher instead of sparkling) and the foam where
//   the horizontally displaced surface would fold (its Jacobian below a threshold). Nothing is
//   displaced: the surface stays a flat plane at its height (M5 decision 8).
// - **The surface** is a shading model of the material system, "water surface" (gpu::WaterSurface,
//   Water/Blocks.h): absorption and scattering per colour channel, the weight of each cascade (a
//   small body leaves out the waves longer than itself), a roughness without waves, the foam, and
//   the shore. Shaders/water.slang evaluates it: the normal and roughness from the weighted
//   cascades, lit by the shared light model (lighting.slang, shade(): the sun's highlight and the
//   environment's reflection with water's reflectance of 0.02, the sun's visibility at the surface);
//   the light scattered back by the water along the ray's length under the surface, and the
//   per-channel transmittance the scene behind is multiplied by, read from the scene's depth in
//   place; the shore fade and foam from the depth under the surface rebuilt from that depth.
// - **The pass** (draw): after the opaque scene, before the blended draws, the surfaces are shaded
//   over the scene with dual-source blending (colour plus scene times transmittance), testing the
//   depth they also read, without writing it; then a depth-only draw of the same geometry stamps
//   their depth, so blended draws and particles behind them are hidden and the next frame's particle
//   collisions see them. Shading without sorting and without depth is right because every surface is
//   horizontal over an opaque bed: a ray entering one body meets its bed before any water behind
//   it. Surfaces are drawn from above only: with the camera below one, it is not drawn.
// - **Bodies.** Any horizontal mesh whose material is a water surface is a bin of the GPU scene that
//   only this pass draws (GpuScene.h, Bucket::water); the sea is a plane at a height drawn by the pass
//   itself out to the view's range. Each body's height is published (addBody) so the particles'
//   depth collisions pass through water (particle::setPassThroughHeights).
//
// The simulation is skipped on frames that draw no water: no sea, or the camera below it, and no
// water instance shown. BF2_REND_VK_WATER_DEBUG=1 leaves the ground's sun map out (full sun on every
// surface without a baked shadow), for checking the terrain's shadow on the highlight (until M5.14). Not thread-safe; the renderer's thread only. No D3D or engine type appears
// here, and nothing here knows retail content (README, Rules). Design: docs/subsystems/renderer/ (M5.11,
// M5 decision 8).
#ifndef RENDVK_WATER_WATER_H
#define RENDVK_WATER_WATER_H

#include "../Gfx/Device.h"
#include "../Material/Material.h"
#include "../Scene/Scene.h"
#include "Blocks.h"

#include <cstdint>

namespace rendvk {
namespace water {

// The level's waves.
struct Settings
{
    float windSpeed = 7.0f;       // metres per second, at ten metres above the water
    float windDirection = 45.0f;  // degrees from world +x towards +z: where the wind blows to
    // How far the crests lean, for the foam: the horizontal displacement the Jacobian is taken of, as
    // a share of the waves' height gradient (1 is Tessendorf's choppy waves).
    float choppiness = 1.0f;
};

// The settings in use; a change makes the spectrum again before the next frame's simulation.
const Settings& settings();
void set(const Settings& settings);

// The sizes of the cascades in metres, largest first.
extern const float kCascadeSize[gpu::kWaterCascades];

// --------------------------------------------------------------------------------------- surface

// The water surface model, registered on the first call.
material::ModelId model();

// A water surface.
struct Desc
{
    const char* name = nullptr;  // for logs; may be null
    // Per metre, linear RGB. Light travelling d metres through the water keeps exp(-(a + s) d) of
    // itself; the scattering also sends the sun's and the sky's light back to the viewer.
    float absorption[3] = {0.35f, 0.08f, 0.05f};
    float scattering[3] = {0.004f, 0.008f, 0.010f};
    // The weight of each cascade's waves, largest first (weightsForSize gives a body's).
    float waves[gpu::kWaterCascades] = {1.0f, 1.0f, 1.0f};
    float roughness = 0.04f;     // perceptual, without the waves
    float foamStrength = 1.0f;   // of the foam where the waves fold
    float shoreFade = 0.15f;     // metres of depth over which the surface fades in at the shore
    float shoreFoamDepth = 0.4f; // metres of depth over which the shore foam fades out
    float shoreFoam = 0.5f;      // the shore foam's strength
    float foamColour[3] = {0.75f, 0.78f, 0.80f};
    float foamRoughness = 0.7f;
    material::State state = defaultState();

    // Opaque and two-sided: drawn whichever way the mesh's triangles face.
    static material::State defaultState()
    {
        material::State s;
        s.twoSided = true;
        s.decals = false;
        return s;
    }
};

gpu::WaterSurface block(const Desc& desc);
material::Instance create(const Desc& desc);
bool update(material::Instance instance, const Desc& desc);

// The cascade weights for a body `size` metres across (its smaller horizontal extent; 0 or less for
// the open sea): a cascade whose size is at most half the body's draws fully, one larger than the
// body not at all, linear between.
void weightsForSize(float size, float out[gpu::kWaterCascades]);

// ------------------------------------------------------------------------------------ the bodies

// The sea: an infinite horizontal plane at `height` with the surface `instance`, drawn out to the
// view's range. `on` false removes it.
void setSea(bool on, float height, material::Instance instance);

// A body's published height, for the particles that pass through water. A removed body's handle is
// stale; calls on it or the null handle do nothing.
struct BodyId
{
    uint32_t index = 0;
    uint32_t generation = 0;
    explicit operator bool() const { return generation != 0; }
};
BodyId addBody(float height);
void setBodyHeight(BodyId body, float height);
void removeBody(BodyId body);

// The sun's visibility over the ground (a texture's channel placed in world x and z; texel (i, j)
// centred at origin + (i, j) * spacing), for surfaces without a visibility of their own. A null
// texture: fully lit.
struct SunMap
{
    gfx::Texture texture;
    uint8_t channel = 1;
    float originX = 0.0f;
    float originZ = 0.0f;
    float spacingX = 1.0f;
    float spacingZ = 1.0f;
};
void setSunMap(const SunMap& map);

// ------------------------------------------------------------------------------------- the frame

// Advances the water's clock by `seconds` (0 while paused); called once a frame. BF2_REND_VK_WIND_TIME
// holds it at that many seconds, as it holds the wind's.
void advance(float seconds);

// The frame's simulation, outside a pass on `cmd`, before the scene pass (scene::begin): publishes
// the bodies' heights to the particles and, when the frame draws water as seen from `view`, runs
// the cascades' passes.
void update(gfx::CommandList& cmd, const scene::View& view);

// What the frame constants carry (Water/Blocks.h), the scene's depth left for the caller to set.
gpu::WaterFrame frame();

// The water pass, in the open scene after the opaque draws (the world half, before the blended
// draws): reads the depth in place (scene::readDepth), shades the water instances and the sea over
// the scene, then stamps their depth (scene::writeDepth) and leaves the scene pass open with its
// depth read-only again. Does nothing in a frame without water.
void draw(gfx::CommandList& cmd);

// Ends the frame: hands its counts to the device's timing ("water <name>").
void endFrame();

// Registers the surface model's scene entries and makes the simulation's and the sea's pipelines;
// called with the scene's (scene::prepare), after the scene's passes are registered.
void prepare();

// Drops the GPU resources; the settings, bodies and sea stay. Called when the device goes
// (scene::release).
void release();

} // namespace water
} // namespace rendvk

#endif // RENDVK_WATER_WATER_H
