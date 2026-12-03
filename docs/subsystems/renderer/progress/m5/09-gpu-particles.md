# M5.9 GPU particles

Status: see the [index](../m5-world.md). After M5.2.

## Scope

A native particle system simulated, sorted and drawn on the GPU (decision 7). It knows no retail
template; M5.10 brings the retail effects into it.

- **Emitters.** An emitter description: spawn (rate, bursts, distance moved), shape, initial ranges
  (velocity, size, rotation, colour, lifetime), forces (gravity, drag, wind), curves over the
  particle's life (size, colour, opacity, rotation speed) baked into small tables, collision
  (bounce or die) with the depth buffer and with a plane the owner sets (retail's bundles set one),
  holding to a plane's height (M5.1: 34 retail templates ride the water surface), the texture and its frames, and how it draws. An emitter instance
  is placed by its owner when it moves and can be attached, stopped and released.
- **Simulation.** Particle pools on the GPU; each frame a compute pass emits, a second updates and
  retires, with no CPU per particle. The CPU hands over only emitter instances' changes, and keeps
  what an owner may ask (alive, finished) from the emitter's own settings, never from a readback.
- **Drawing.** Billboards, velocity-aligned billboards and ribbons (a chain of particles drawn as a
  strip, for trails: each emitter keeps its particles in a ring of its own, in spawn order, so a
  ribbon reads its neighbours without a sort). Blended particles are keyed into the scene's one GPU
  sort of blended draws (M5.2) and draw premultiplied, so additive and blended particles share one
  stream and interleave with transparent meshes. Lit by the sun and the ambient, with the sun's
  visibility at the particle (the terrain's baked shadow now, M6's cascades later; 391 retail
  templates darken in shade), softened where they meet opaque depth, and through the air hook's
  premultiplied form (M5.2); the lighting reads the froxel grid (M5.8) once M6's clustered lights fill it.
  Mesh particles write their range of the scene's transient instance stream (M5.2) and draw with
  their scene materials.
- **First person.** Emitters can draw in the overlay layer with its view, after the world, as the
  first-person meshes do.
- Capacities and the GPU time from M5.1's firefight counts.

## Done when

A test scene of native emitters (`BF2_REND_VK_*` flag) shows each spawn mode, force, collision,
curve and draw mode, sorted correctly against each other and against transparent meshes,
validation-clean, with its GPU time at M5.1's counts recorded.

## Notes

### 2026-12-01 — done

Built as the scope and decisions 7 and 17 say (README: Particles; GPU scene, Quad draws):

- **Emitters and instances** (`Particle/`): spawning by rate, bursts and distance moved; point,
  sphere, box and disc shapes in a cone; ranges of speed, life, size, rotation, spin and colour;
  gravity and drag towards the wind; six curves baked into 32 samples; bounce or die against the
  last frame's depth and the owner's plane, holding to that plane; local space; texture frames;
  billboard, velocity-aligned, oriented, ribbon and mesh draws; lit per corner with the volume,
  emissive, additive, softened. 65,536 particles in rings, 4,096 instances, 2,048 emitters; the CPU
  counts spawns and knows `finished` from the settings, with no readback.
- **The sort.** Particles are quad records in the GPU scene's blended list (`gpuscene::setQuadWriter`);
  the sort's draw pass draws a run of them as one draw of up to 64 quads, through the blended
  pipeline's particle path (`Shaders/particledraw.slang`). The overlay layer has a list of its own,
  drawn after the overlay's parts. Mesh particles are a transient stream's rows (8,192).
- **The scene's depth.** Sampled now: the blended draws run in a pass with the depth read-only
  (`scene::readDepth`, `gfx::DepthAttachment::readOnly`), and the overlay draws over a depth target
  of its own, so the world's depth lives to the next frame's collisions (`scene::previousDepth`).
  M5.11's water reads the depth the same way.
- **Shade.** The sun's visibility at a particle is the terrain's baked lightmap (green), handed over
  by the terrain adapter each frame, until M6's cascades.

Not built, for M5.10 or later: retail's templates and `IParticleSystemManager` (M5.10); mesh
particles in the overlay layer (they draw in the world); gravity in local space acts along the
instance's axes; a particle high above shaded ground is shaded as the ground below it.

**Checks.** `tools/rendvk/particles.txt` (new; `BF2_REND_VK_PARTICLE_TEST=1`, the test row on Dalian
Plant's spawn screen, then spawned for the first-person glow) passes, validation 0 errors and 0
warnings. The captures show the smoke drawn behind and in front of the blended glass pane and through
it, the sparks, the atlas frames with their colour curve, the ripples held on their plane, the debris
cubes bouncing off the cooling tower's depth and fading out, and the glow over the first-person
weapon. Not seen in a capture: the sparks bouncing off the ground (the spawn screen's row floats
above a roof) and the trail's ribbon at close range. `reload` passes, validation 0 errors and 0
warnings. The D3D9 flavour still compiles (`rend-d3d9-check`).

**Cost** (`--timing`, particles.txt, ms p50 / p95 / p99 / max over the run; in the steady phase
479 / 518 particles alive p50 / max and 104 / 120 mesh rows, about M5.1's firefight of 531 sprites
and 115 mesh particles; 328 / 376 keys in view): `particle update` 0.02 / 0.02 / 0.03 / 0.05,
`particle emit` 0.01 / 0.01 / 0.01 / 0.02, `particle keys` 0.01 / 0.01 / 0.02 / 0.04, `particle mesh
rows` 0.03 / 0.03 / 0.03 / 0.05, the `scene blended` pass (transparent meshes and particles)
0.21 / 0.23 / 0.24 / 0.26, and the CPU side (`cpu:particles`) 0.15 / 0.21 / 0.25 / 0.76. The blended
sort (`sort count`, `scan`, `scatter`, `emit`; 0.28 together at p50) is sized for its capacity, as
before.
