// rend-rewrite M5.9: GPU particles (M5 decisions 7 and 17; M5.10 added decision 20's features).
//
// An emitter is a description: how it spawns (a rate, bursts, a distance moved), the shape new
// particles start in and their initial ranges (direction, speed, lifetime, size, rotation, spin,
// colour), the forces on them (gravity, drag towards the wind), curves over their life (colour,
// opacity, size, spin, gravity, drag), collision (with the opaque depth and with a plane its owner
// sets; bounce or die), holding to that plane, its texture and frames, and how it draws (billboard,
// velocity-aligned, oriented, ribbon or a GPU-scene mesh). An instance is an emitter placed by its
// owner, who moves it, stops it and releases it.
//
// - Rings: each instance reserves a run of the particle pool sized from its emitter (the most
//   particles it can hold: spawns times the longest life, Desc::capacity). The CPU counts each
//   frame's spawns from the emitter's settings and the instance's motion; a compute pass fills them
//   in the ring in spawn order from a hash of their ordinal, overwriting the oldest. So the CPU knows
//   when an instance is finished (stopped, and its last particle past the longest life) with no
//   readback, and a ribbon finds its neighbours by ordinal.
// - Simulation: each frame, before the GPU scene's culling, one pass ages and moves the live
//   particles (Shaders/particlesim.slang, csUpdate) and a second writes the new ones (csEmit); no
//   work per particle on the CPU. Depth collisions read the depth of the frame before, reprojected
//   with its camera.
// - Drawing: each live particle (each ribbon segment) is a key of the GPU scene's one sort of blended
//   draws (gpuscene::setQuadWriter), so particles interleave with transparent meshes and with each
//   other, back to front; neighbouring particle records after the sort draw as one draw. They draw
//   premultiplied (additive ones with alpha 0), lit per corner in the vertex stage by the sun and the
//   sky with the corner's normal leaning outward by the emitter's volume, the sun's visibility at the
//   particle read from a map over the ground (setShade; M6's cascades later), softened against the
//   opaque depth and through the air hook (Shaders/particledraw.slang). Mesh particles are rows of a
//   transient stream of the GPU scene, drawn with their meshes' materials.
// - Layers: an instance in the overlay layer draws after the world, over the cleared depth, with the
//   overlay's view (scene::overlay), sorted among the overlay's particles; mesh particles draw in the
//   world.
//
// No D3D or engine type appears here, and nothing here knows retail content (README, Rules): the
// retail layer converts its templates into emitters (M5.10). Not thread-safe: the render thread only.
// Design: docs/subsystems/renderer/ (M5.9).
#ifndef RENDVK_PARTICLE_PARTICLE_H
#define RENDVK_PARTICLE_PARTICLE_H

#include "Blocks.h"

#include "../Gfx/Device.h"
#include "../GpuScene/GpuScene.h"
#include "../Scene/Scene.h"

#include <cstdint>

namespace rendvk {
namespace particle {

// The pool's particles, the instances that can live at once, the emitters, and the most one
// instance's ring holds.
constexpr uint32_t kPoolCapacity = 65536;
constexpr uint32_t kMaxInstances = 4096;
constexpr uint32_t kMaxEmitters = 2048;
constexpr uint32_t kMaxRing = 8192;
// The mesh particles' stream rows.
constexpr uint32_t kMeshRows = 8192;
// The speed the ring's estimate assumes for an emitter that spawns by distance, metres per second.
constexpr float kAssumedSpeed = 60.0f;

struct EmitterId
{
    uint32_t index = 0;
    uint32_t generation = 0;  // 0 only for the null handle
    explicit operator bool() const { return generation != 0; }
};

struct InstanceId
{
    uint32_t index = 0;
    uint32_t generation = 0;
    explicit operator bool() const { return generation != 0; }
};

enum class Shape : uint8_t
{
    point,
    sphere,  // within an ellipsoid of radii extent (a sphere when they are equal)
    box,     // within a box of half extents extent
    disc,    // within a ring of radii innerRadius..extent[0] across the emitter's x and z, `arc` degrees of
             // it centred on the z axis, extent[1] up and down along y (a band of a cylinder)
};

enum class Draw : uint8_t
{
    billboard,  // a quad facing the camera, turned by its rotation
    velocity,   // a quad facing the camera, its length along the velocity (stretch)
    oriented,   // a quad across the emitter's x and z axes, turned by its rotation about y
    ribbon,     // a strip through each instance's particles in spawn order, its width their size
    mesh,       // a GPU-scene mesh variant, scaled by the size, turned by the rotation
};

enum class Collision : uint8_t
{
    none,
    bounce,  // the speed into the surface reversed times `bounce`, the speed along it less `friction`
    die,     // retired where it meets a surface
};

// A curve over the particle's life: up to kMaxKeys keys (age 0 to 1, rising), linear between them
// and flat beyond the first and last; no keys is 1 throughout. Baked into kParticleCurveSamples
// samples.
struct Curve
{
    static constexpr uint32_t kMaxKeys = 8;
    uint32_t count = 0;
    float age[kMaxKeys] = {};
    float value[kMaxKeys] = {};
};

// A colour curve: linear RGB multipliers, keyed as Curve.
struct ColourCurve
{
    static constexpr uint32_t kMaxKeys = 8;
    uint32_t count = 0;
    float age[kMaxKeys] = {};
    float value[kMaxKeys][3] = {};
};

// A burst: `count` particles at `time` seconds after the instance starts, then every `interval`
// seconds `repeats` more times (repeats < 0: for as long as it spawns).
struct Burst
{
    float time = 0.0f;
    uint32_t count = 0;
    float interval = 0.0f;
    int32_t repeats = 0;
};

struct Desc
{
    const char* name = nullptr;  // for logs; copied

    // Spawning: `rate` particles a second, `perMetre` for each metre the instance moves, and the
    // bursts; for `duration` seconds after `delay` (duration 0: until stopped).
    float rate = 0.0f;
    float perMetre = 0.0f;
    static constexpr uint32_t kMaxBursts = 4;
    Burst bursts[kMaxBursts];
    uint32_t burstCount = 0;
    float delay = 0.0f;
    float duration = 0.0f;
    // An instance starts as if it had been running for `prewarm` seconds (its spawns over that time
    // made in its first frame, spread over their ages and moved by the forces).
    float prewarm = 0.0f;

    // Where new particles start, in the emitter's space, and how they leave: within a cone of
    // `coneAngle` degrees about `direction` (180: any direction), at a speed in `speed`, plus the
    // share `inherit` of the instance's velocity.
    // `outward`: the cone is about the direction from the shape's centre (the disc's axis) to where
    // the particle starts, rather than about `direction` (which a start at the centre keeps).
    Shape shape = Shape::point;
    float extent[3] = {0.0f, 0.0f, 0.0f};
    float innerRadius = 0.0f;  // disc
    float arc = 360.0f;        // disc, degrees
    bool outward = false;
    float direction[3] = {0.0f, 1.0f, 0.0f};
    float coneAngle = 0.0f;
    float speed[2] = {0.0f, 0.0f};
    float inherit = 0.0f;
    // New particles' speed over the instance's spawning time (0 at its start after the delay, 1 at
    // the end of its duration; with no duration, its value at 0).
    Curve speedOverDuration;

    // Initial ranges, each particle a random point in each.
    float lifetime[2] = {1.0f, 1.0f};  // seconds
    float size[2] = {1.0f, 1.0f};      // metres
    float rotation[2] = {0.0f, 0.0f};  // degrees
    float spin[2] = {0.0f, 0.0f};      // degrees per second
    float colourA[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // linear RGB, opacity; a random mix of A and B
    float colourB[4] = {1.0f, 1.0f, 1.0f, 1.0f};

    // Forces: gravity in world space, metres per second squared; drag pulling the velocity towards
    // the wind's times `wind` (Wind/Wind.h; 0: still air), `drag` per second (linear in the speed
    // through the air) and `quadraticDrag` per metre (an acceleration of quadraticDrag times the
    // speed squared, as air resistance at speed).
    float gravity[3] = {0.0f, 0.0f, 0.0f};
    float drag = 0.0f;
    float quadraticDrag = 0.0f;
    float wind = 0.0f;

    // Curves over the life, multiplying the particle's own values (dragCurve both drags).
    ColourCurve colourCurve;
    Curve opacityCurve;
    Curve sizeCurve;
    Curve spinCurve;
    Curve gravityCurve;
    Curve dragCurve;

    // Collision with the opaque depth of the last frame (where the particle was on screen) and with
    // the instance's plane (InstanceDesc::plane), at a radius of `radius` times its size.
    Collision collision = Collision::none;
    bool collideDepth = true;
    bool collidePlane = true;
    float bounce = 0.4f;
    float friction = 0.2f;
    float radius = 0.25f;
    // Kept on the instance's plane: moved onto it each frame, its speed across it removed.
    bool holdToPlane = false;
    // Lives in the instance's space and moves with it (no collision).
    bool localSpace = false;

    // The texture: linear colour through its sRGB view, alpha the coverage; null for a soft disc, or
    // on a velocity-aligned quad a streak, brightest at its head and fading out to its tail.
    // Its frames are a grid of `frameColumns` by `frameRows`, `frameCount` of them read row by row;
    // they play once over the life (overLife), at `framesPerSecond` from a random frame, or one
    // frame is chosen at random (randomFrame). A ribbon shows the first frame along its length.
    gfx::Texture texture;
    uint32_t frameColumns = 1;
    uint32_t frameRows = 1;
    uint32_t frameCount = 1;
    float framesPerSecond = 0.0f;
    bool framesOverLife = false;
    bool randomFrame = false;

    // How it draws, and how it is lit: `lit` scales the sun's and the sky's light on its colour
    // (0 unlit); `emission` adds its colour as light, cd/m2 per unit; `additive` 0 blends it over what
    // is behind, 1 adds it; `volume` leans each corner's normal outward (0 flat, 1 a hemisphere); it
    // fades over `softness` metres into opaque surfaces and towards the near plane.
    Draw draw = Draw::billboard;
    float stretch = 0.0f;       // velocity: seconds of motion its length adds
    float aspect = 1.0f;        // velocity: its length over its width (the size) at rest
    // velocity: its least width on screen, pixels; a thinner particle is drawn this wide with its
    // opacity scaled down by as much, so a thin streak far off neither vanishes nor flickers (0: off)
    float minPixels = 0.0f;
    float ribbonTiling = 0.0f;  // ribbon: texture repeats per segment; 0 once along the age
    float lit = 1.0f;
    float emission = 0.0f;
    float additive = 0.0f;
    float volume = 0.5f;
    float softness = 0.5f;
    // The point of a quad (billboard, velocity-aligned or oriented) that sits on the particle, in the
    // quad's own frame before its rotation: x across, y up (along the velocity), -0.5..0.5 its edges.
    float pivot[2] = {0.0f, 0.0f};

    // Draw::mesh: the mesh variant, and its radius at scale 1 (about its origin).
    gpuscene::MeshId mesh;
    uint32_t variant = 0;
    float meshRadius = 1.0f;

    // The ring each instance reserves: the most particles it holds. 0: estimated from the rate (and
    // the distance spawns at kAssumedSpeed) times the longest life, plus the bursts. At most kMaxRing.
    uint32_t capacity = 0;
};

// Registers an emitter. Returns the null handle, after logging why, for no spawns, a lifetime of 0, a
// mesh draw without a live mesh, or when kMaxEmitters are registered.
EmitterId addEmitter(const Desc& desc);
// Removes an emitter and every instance of it at once.
void removeEmitter(EmitterId emitter);
bool alive(EmitterId emitter);

enum class Layer : uint8_t
{
    world,
    overlay,  // after the world, over the cleared depth, with the overlay's view
};

// The owner's plane: a point p is on it where dot(p, normal) + offset = 0; particles live above it.
struct Plane
{
    float normal[3] = {0.0f, 1.0f, 0.0f};
    float offset = 0.0f;
};

struct InstanceDesc
{
    EmitterId emitter;
    const float* transform = nullptr;  // 16 floats, row vectors, affine; copied
    Layer layer = Layer::world;
    bool hasPlane = false;
    Plane plane;
    float opacity = 1.0f;     // multiplies its particles' opacity
    float spawnScale = 1.0f;  // multiplies its spawns (the ring is sized for 1)
    float speedScale = 1.0f;  // multiplies new particles' speed
    float sizeScale = 1.0f;   // multiplies its particles' size
    float timeScale = 1.0f;   // its clock's rate: its spawning and its particles' ageing and motion
    uint32_t seed = 0;        // 0: one of its own
};

// Places an instance; it starts spawning from the next frame. Returns the null handle, after logging
// why, for a stale emitter or no transform, or (logged once) when kMaxInstances live or the pool has
// no run for its ring.
InstanceId addInstance(const InstanceDesc& desc);

// Moves it: its velocity is the move over the frame's time, and new particles start along the path.
void setTransform(InstanceId instance, const float* transform);
void setPlane(InstanceId instance, const Plane* plane);  // null: none
void setOpacity(InstanceId instance, float opacity);
void setSpawnScale(InstanceId instance, float spawnScale);
void setSpeedScale(InstanceId instance, float speedScale);
void setSizeScale(InstanceId instance, float sizeScale);
void setTimeScale(InstanceId instance, float timeScale);
// The velocity new particles inherit a share of (Desc::inherit), when the owner knows it; null: the
// move over the frame.
void setVelocity(InstanceId instance, const float* velocity);
void setLayer(InstanceId instance, Layer layer);

// Stops its spawning; its particles live out their lives.
void stop(InstanceId instance);
// Hands it to the system: it is removed once finished. The handle goes stale.
void release(InstanceId instance);
// Removes it at once, with its particles.
void remove(InstanceId instance);
bool alive(InstanceId instance);
// Finished: it spawns no more (stopped, or past its duration) and its last particle is past the
// emitter's longest life; known from the emitter's settings, never read back.
bool finished(InstanceId instance);

// Removes every instance (a level's unload); emitters stay.
void clear();

// The sun's visibility over the ground (the terrain's baked shadow until M6's cascades): `texture`'s
// channel `channel` (0 red to 3 alpha), texel (i, j) centred at world x = originX + i * spacingX,
// z = originZ + j * spacingZ. A null texture: full sun. Compared, so it may be set every frame.
struct Shade
{
    gfx::Texture texture;
    uint8_t channel = 1;
    float originX = 0.0f;
    float originZ = 0.0f;
    float spacingX = 1.0f;
    float spacingZ = 1.0f;
};
void setShade(const Shade& shade);

// Heights of horizontal surfaces that particles pass through (since M5.11: water): a point of the
// depth the collisions read that lies within kPassThroughTolerance of one of them is not collided
// with, so debris sinks rather than bouncing on the water. Particles held to a plane keep it. At most
// kMaxPassThrough; more are logged once and left out.
constexpr uint32_t kMaxPassThrough = 8;
constexpr float kPassThroughTolerance = 0.05f;  // metres
void setPassThroughHeights(const float* heights, uint32_t count);

// Advances the particles' clock by `seconds` (0 while paused); called once a frame before update().
void advance(float seconds);

// The frame's simulation, outside a pass on `cmd`, before the GPU scene's culling pass
// (gpuscene::cull), with the camera of the scene begun (scene::begin calls it): counts each live
// instance's spawns, uploads the instances, ages, moves and collides the live particles and writes
// the new ones. Its keys go into the blended sort during the culling pass.
void update(gfx::CommandList& cmd, const scene::View& view);

// What the frame constants carry for drawing particles (Particle/Blocks.h). The depth and the
// overlay's absence are the scene's to fill.
gpu::ParticleFrame frame();

// Hands the frame's counts to the device's timing ("particles <name>"). Called with the scene's frame
// end.
void endFrame();

// Makes the passes' pipelines; called with the scene's (scene::prepare).
void prepare();
// Drops the GPU objects; emitters and instances stay, their particles are lost. Called with the
// scene's.
void release();

struct Stats
{
    uint32_t emitters = 0;
    uint32_t instances = 0;   // live
    uint32_t ringSlots = 0;   // reserved by them
    uint32_t spawned = 0;     // this frame
    // Read back, up to three frames old:
    uint32_t alive = 0;       // particles alive after the update
    uint32_t keys = 0;        // blended draws written for the camera's view
    uint32_t overlayKeys = 0; // and for the overlay
    uint32_t meshRows = 0;    // mesh particles written
    uint32_t meshDropped = 0; // past the stream's rows
};
Stats stats();

} // namespace particle
} // namespace rendvk

#endif // RENDVK_PARTICLE_PARTICLE_H
