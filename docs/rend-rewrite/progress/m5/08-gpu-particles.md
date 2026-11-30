# M5.8 GPU particles

Status: see the [index](../m5-world.md). After M5.1.

## Scope

A native particle system simulated, sorted and drawn on the GPU (decision 7). It knows no retail
template; M5.9 brings the retail effects into it.

- **Emitters.** An emitter description: spawn (rate, bursts, distance moved), shape, initial ranges
  (velocity, size, rotation, colour, lifetime), forces (gravity, drag, wind), curves over the
  particle's life (size, colour, opacity, rotation speed) baked into small tables, collision with
  the heightfield (bounce or die), the texture and its frames, and how it draws. An emitter instance
  is placed by its owner each frame and can be attached, stopped and released.
- **Simulation.** Particle pools on the GPU; each frame a compute pass emits, a second updates and
  retires, with no CPU per particle. The CPU hands over only emitter instances' changes.
- **Drawing.** Billboards, velocity-aligned billboards and ribbons (a chain of particles drawn as a
  strip, for trails). All blended particles go through one GPU depth sort and draw premultiplied, so
  additive and blended ones share one sorted stream. Lit by the sun and the ambient, softened where
  they meet opaque depth. Mesh particles: the particle pool drives instances of pool meshes drawn
  with their scene materials.
- **First person.** Emitters can draw in the overlay layer with its view, after the world, as the
  first-person meshes do.
- Capacities and the GPU time from M5.1's firefight counts.

## Done when

A test scene of native emitters (`BF2_REND_VK_*` flag) shows each spawn mode, force, collision,
curve and draw mode, sorted correctly against each other and against transparent meshes as far as
the design allows (recorded), validation-clean, with its GPU time at M5.1's counts recorded.
