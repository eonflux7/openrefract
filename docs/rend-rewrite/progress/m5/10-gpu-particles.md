# M5.10 GPU particles

Status: see the [index](../m5-world.md). After M5.2.

## Scope

A native particle system simulated, sorted and drawn on the GPU (decision 7). It knows no retail
template; M5.11 brings the retail effects into it.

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
  premultiplied form (M5.2); the lighting reads the froxel grid (M5.9) once M6's clustered lights fill it.
  Mesh particles write their range of the scene's transient instance stream (M5.2) and draw with
  their scene materials.
- **First person.** Emitters can draw in the overlay layer with its view, after the world, as the
  first-person meshes do.
- Capacities and the GPU time from M5.1's firefight counts.

## Done when

A test scene of native emitters (`BF2_REND_VK_*` flag) shows each spawn mode, force, collision,
curve and draw mode, sorted correctly against each other and against transparent meshes,
validation-clean, with its GPU time at M5.1's counts recorded.
