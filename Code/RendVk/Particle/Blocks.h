// rend-rewrite M5.9: the particles' blocks, written once for C++ and Slang (Gfx/ShaderShared.h gives
// the rules).
//
// ParticleEmitterRecord is an emitter's settings as the CPU writes them when the emitter is added,
// with its curves baked into kParticleCurveRows rows of the curve table; ParticleInstanceRecord is a
// placed emitter as the CPU writes it each frame it lives; ParticleRecord is one particle of the pool,
// written by the GPU passes only (Shaders/particlesim.slang); ParticleFrame is what the blended
// pipeline needs to draw the particles (Shaders/particledraw.slang), carried by the frame constants.
// Native (README, Rules). Design: docs/subsystems/renderer/ (M5.9, M5 decision 17).
#ifndef RENDVK_PARTICLE_BLOCKS_H
#define RENDVK_PARTICLE_BLOCKS_H

#include "../Gfx/ShaderShared.h"

#ifdef __cplusplus
namespace rendvk {
namespace particle {
namespace gpu {
using ::rendvk::gpu::float4;
using ::rendvk::gpu::uint;
using ::rendvk::gpu::uint4;
#endif

// ParticleEmitterRecord::kinds.x, the shape new particles start in (emitter space).
RVK_PUBLIC static const uint kParticleShapePoint = 0;
RVK_PUBLIC static const uint kParticleShapeSphere = 1;  // within an ellipsoid of radii extent.xyz
RVK_PUBLIC static const uint kParticleShapeBox = 2;     // within a box of half extents extent.xyz
// Within a ring of radii shape2.x..extent.x across x and z, an arc of shape2.y radians centred on z,
// extent.y up and down along y.
RVK_PUBLIC static const uint kParticleShapeDisc = 3;

// ParticleEmitterRecord::kinds.y, how a particle draws.
RVK_PUBLIC static const uint kParticleDrawBillboard = 0;  // a quad facing the camera
RVK_PUBLIC static const uint kParticleDrawVelocity = 1;   // a quad facing the camera, stretched along the velocity
RVK_PUBLIC static const uint kParticleDrawOriented = 2;   // a quad across the emitter's x and z axes
RVK_PUBLIC static const uint kParticleDrawRibbon = 3;     // a strip through the particles in spawn order
RVK_PUBLIC static const uint kParticleDrawMesh = 4;       // a GPU-scene mesh (a transient stream's rows)

// ParticleEmitterRecord::kinds.z, flags.
RVK_PUBLIC static const uint kParticleCollideDepth = 1;   // collides with the opaque depth of the last frame
RVK_PUBLIC static const uint kParticleCollidePlane = 2;   // collides with its instance's plane
RVK_PUBLIC static const uint kParticleCollideDie = 4;     // a collision retires it rather than bouncing it
RVK_PUBLIC static const uint kParticleHoldToPlane = 8;    // kept on its instance's plane
RVK_PUBLIC static const uint kParticleLocalSpace = 16;    // lives in its instance's space, moving with it
RVK_PUBLIC static const uint kParticleFrameOverLife = 32; // its texture's frames play once over its life
RVK_PUBLIC static const uint kParticleFrameRandom = 64;   // it shows one frame, chosen at random
RVK_PUBLIC static const uint kParticleOutward = 128;      // its cone is about the direction out of the shape
// Otherwise the frames play at frames.x per second from a random start, looping.

// ParticleInstanceRecord::refs.y, flags.
RVK_PUBLIC static const uint kParticleInstanceOverlay = 1;  // drawn in the overlay layer
RVK_PUBLIC static const uint kParticleInstancePlane = 2;    // its plane is set

// The curves' samples over the particle's life, at ages 0 to 1 in kParticleCurveSamples even steps.
// An emitter's rows of the curve table: kParticleCurveSamples rows of (colour r, g, b, opacity), then
// as many of (size, spin, gravity, drag), each a multiplier on the particle's own value.
RVK_PUBLIC static const uint kParticleCurveSamples = 32;
RVK_PUBLIC static const uint kParticleCurveRows = 64;

RVK_PUBLIC struct ParticleEmitterRecord
{
    // x: the shape (kParticleShape*), y: how it draws (kParticleDraw*), z: kParticle* flags, w: its
    // first row of the curve table
    RVK_PUBLIC uint4 kinds;
    // xyz: the shape's extent, emitter space; w: the share of the instance's velocity new particles
    // inherit
    RVK_PUBLIC float4 extent;
    // xyz: the direction new particles leave in, emitter space, unit length; w: the cosine of the
    // cone's half angle about it (1: along it; -1: any direction)
    RVK_PUBLIC float4 direction;
    // xy: the speed range, metres per second; zw: the lifetime range, seconds
    RVK_PUBLIC float4 speedLife;
    // xy: the size range (a quad's side, a ribbon's width or a mesh's scale), metres; zw: the
    // rotation range, radians
    RVK_PUBLIC float4 sizeRotation;
    // xy: the spin range, radians per second; z: the stretch of a velocity-aligned quad, seconds (its
    // length grows by the speed times this); w: the volume, how far a corner's normal leans outward
    // (0 flat, 1 a hemisphere)
    RVK_PUBLIC float4 spin;
    // The colour range, linear RGB and opacity: each particle a random mix of the two
    RVK_PUBLIC float4 colourA;
    RVK_PUBLIC float4 colourB;
    // xyz: the gravity, metres per second squared, world space; w: the drag, per second (towards the
    // wind's velocity times its share)
    RVK_PUBLIC float4 forces;
    // x: the share of the wind's velocity the drag pulls towards; y: the bounce, the share of the
    // speed into a surface kept; z: the friction, the share of the speed along it lost; w: the
    // particle's radius for collisions, as a share of its size
    RVK_PUBLIC float4 collision;
    // x: how much the sun and the sky light it (0 unlit, 1 lit); y: its emission, cd/m2 per unit of
    // its colour; z: how additive it is (0 blended over, 1 added); w: the distance over which it
    // fades into opaque surfaces and towards the near plane, metres (0: not softened)
    RVK_PUBLIC float4 light;
    // x: the texture (bindless index, sRGB view; 0: a soft disc); y: frame columns, z: frame rows; w:
    // the frame count
    RVK_PUBLIC uint4 texture;
    // x: frames per second; y: a ribbon's texture repeats per segment (0: once along the age); zw: a
    // quad's pivot, the point of it on the particle in its own frame (-0.5..0.5, x across, y up)
    RVK_PUBLIC float4 frames;
    // x: the mesh's GPU-scene row (gpuscene::MeshId::index); y: its variant; z: asfloat, its radius at
    // scale 1; w unused
    RVK_PUBLIC uint4 mesh;
    // x: the disc's inner radius, y: its arc, radians; z: a velocity-aligned quad's length over its
    // width at rest; w: its least width on screen, pixels (0: none)
    RVK_PUBLIC float4 shape2;
    // x: the quadratic drag, per metre (an acceleration of x times the speed through the air squared);
    // yzw unused
    RVK_PUBLIC float4 forces2;
};
RVK_PUBLIC static const uint kParticleEmitterBytes = 256;

RVK_PUBLIC struct ParticleInstanceRecord
{
    // The instance's space into the world, now and at the end of the last frame: coordinate j is
    // dot(float4(p, 1), transform[j])
    RVK_PUBLIC float4 transform[3];
    RVK_PUBLIC float4 previous[3];
    // xyz: the instance's velocity, metres per second; w: the frame's time step on its clock, seconds
    RVK_PUBLIC float4 velocity;
    // The owner's plane: a point p is on it where dot(p, xyz) + w = 0, above it where positive
    RVK_PUBLIC float4 plane;
    // x: its ring's first slot of the pool, y: the ring's size, z: the ordinal of the frame's first
    // new particle (its count of spawns before this frame), w: the frame's new particles
    RVK_PUBLIC uint4 ring;
    // x: the emitter's row, y: kParticleInstance* flags, z: its seed, w unused
    RVK_PUBLIC uint4 refs;
    // x: opacity scale, y: speed scale, z: size scale, w unused
    RVK_PUBLIC float4 params;
    // The frame's new particles: x, y their speed factor (Desc::speedOverDuration) for the first and
    // the last of them; z: the seconds their ages spread over (the time step, or more in a prewarmed
    // first frame); w unused
    RVK_PUBLIC float4 spawn;
};
RVK_PUBLIC static const uint kParticleInstanceBytes = 192;

// One particle. Dead while life is 0 or age has reached it.
RVK_PUBLIC struct ParticleRecord
{
    RVK_PUBLIC float4 position;  // xyz: world space (the instance's space with kParticleLocalSpace); w: age, seconds
    RVK_PUBLIC float4 velocity;  // xyz: likewise, metres per second; w: its lifetime, seconds
    // x: size, y: rotation, z: spin, w: asfloat, its ordinal (its instance's count of spawns before it)
    RVK_PUBLIC float4 shape;
    RVK_PUBLIC float4 colour;    // linear RGB, opacity, before the curves
};
RVK_PUBLIC static const uint kParticleRecordBytes = 64;

// What the scene's frame constants carry for drawing particles. buffers.x 0: no particles.
RVK_PUBLIC struct ParticleFrame
{
    // x: the pool (ParticleRecord), y: the instances, z: the emitters, w: the curve table
    RVK_PUBLIC uint4 buffers;
    // x: the scene's depth (bindless 2D, read-only while the blended draws run; 0 where it cannot be
    // read: no softening), y: the sampler (linear, clamped), z: the sun's visibility over the ground
    // (bindless 2D; 0 none), w: its channel
    RVK_PUBLIC uint4 refs;
    // The visibility map's texel (i, j) centred at world x = x + i / z, z = y + j / w
    RVK_PUBLIC float4 shade;
    // x: the debug view (BF2_REND_VK_PARTICLE_DEBUG): 0 none, 1 every quad opaque magenta, 2 not
    // softened; yzw unused
    RVK_PUBLIC uint4 debug;
};

#ifdef __cplusplus
static_assert(sizeof(ParticleEmitterRecord) == kParticleEmitterBytes, "ParticleEmitterRecord rows");
static_assert(sizeof(ParticleInstanceRecord) == kParticleInstanceBytes, "ParticleInstanceRecord rows");
static_assert(sizeof(ParticleRecord) == kParticleRecordBytes, "ParticleRecord rows");
static_assert(sizeof(ParticleFrame) == 64, "ParticleFrame rows");
} // namespace gpu
} // namespace particle
} // namespace rendvk
#endif

#endif // RENDVK_PARTICLE_BLOCKS_H
