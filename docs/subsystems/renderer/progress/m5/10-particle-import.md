# M5.10 Particle import

Status: see the [index](../m5-world.md). After M5.9.

## Scope

The vanilla effects through the native particles (decisions 7, 18 to 20).

- **The import.** Every vanilla particle template M5.1 lists becomes a native emitter description:
  the five instance types, trails as ribbons, mesh particles as mesh draws, the NSA systems. Where a
  template uses something the native emitter lacks and the effect needs it, the retail layer
  converts it into native terms (a curve, a force, a spawn mode); the native system gets no field for
  retail's sake. What is not converted is listed in the notes.
- **Native additions** (decision 20): quadratic drag, prewarm, a speed curve over the emitter's
  duration, an instance time scale, an owner-given velocity, ellipsoid, ring and outward shapes, a
  quad pivot; the particle test row shows them.
- **Systems emitting systems** (decision 19): carriers moved by the adapter on the CPU, each owning a
  native instance of its child template.
- **The adapter.** `IParticleSystemManager` and the particle systems the engine creates implemented
  over native emitter instances: creation, attachment, placement, stop, the engine's queries
  answered from the emitters' CPU state as M5.1 finds they must be, and level unload. Retail's CPU
  simulation is not run.
- First-person effects (muzzle flashes, the held weapon's smoke) through the overlay.

## Done when

On the M4.7 maps a firefight with bots, vehicles and artillery shows the vanilla effects
(explosions, smoke, muzzle flashes, trails, debris, dust), validation-clean, with live counts and GPU
time recorded, and a reload leaving no emitter or pool behind.

## Notes

### 2026-12-01 — done

Built as the scope and decisions 18 to 20 say (README: Particles, the vanilla effects):

- **The adapter** (`Adapter/Particles.{h,cpp}`). As built, decision 18 differs in one point: retail's
  `ParticleSystemManager` stays registered for its settings, console rows and template registries,
  and in the Vulkan build its instance calls forward to the adapter (`BF2_REND_VK` arms in
  `Geom/ParticleSystem/ParticleSystemManager.cpp`) instead of the adapter registering a manager of
  its own; retail's instances, pools and CPU simulation still never run. Template textures load by
  name, not into retail's particle atlas (`ParticleTemplateResources.h`): with the atlas, templates
  whose textures it held had no texture of their own and drew as soft discs, cropped into squares by
  their frame grid.
- **The conversion**, cached per template: spawning, shapes, ranges, forces, the cubic graphs as
  curve keys, collision, frames, light and the draw modes (sprites, trails as ribbons, oriented
  quads, alpha-blended mesh particles as GPU-scene meshes through a second bundled template of
  their `.bundledMesh`, additive mesh particles as emissive velocity-aligned quads).
- **The instances** answer every slot the engine calls, from CPU state; type-3 systems move their
  carriers on the CPU (decision 19).
- **Native additions** (decision 20): ellipsoid and ring shapes, outward emission, prewarm, the speed
  curve over the duration, quadratic drag, an instance time scale and velocity, the quad pivot. The
  test row gains a blast (re-fired at time scales 1 and 0.25) and a ground puff on its pivot. Records
  grow to 256 (emitter) and 192 (instance) bytes.
- The level's unload removes every instance, converted emitter and mesh template, and logs what the
  native particles have left.

Not converted (README lists them): a start age, single spawns, the light map intensity offset, alpha
cull, draw order, emit priority and pool pressure, distance tiers and near culling, plane history,
the per-axis cone, the rotation graph's hold on the flipbook, emission stopping when unseen, the
trails' texture scroll and plane count, the random-start-frame setting, the first-person field of
view and the correlation of size with speed. Seen and left: first-person smoke looks larger and
brighter than retail's (the overlay's field of view, and the ground's lightmap as its shade, so it is
sunlit indoors until M6's cascades); fire quads meeting the ground show a soft but visible edge;
colours are mapped by eye.

**Checks** (all validation 0 errors and 0 warnings). `tools/rendvk/effects.txt` (new: Dalian Plant,
shots with captures during and after, the kit's slots 4 and 5 thrown, half a minute of the bots'
fight) passes; the captures show the impacts' dust and chips textured, the shell casings, the
first-person smoke and the grenade's fire and sparks; the mesh particles' shards load (the stream's
mesh particle variants). `particles.txt` passes with the new test columns. `decals` and `firefight`
on Dalian Plant pass with the vanilla effects. `reload` passes, and every level unload, after the
reload and after each fight, logs 0 emitters, 0 instances and 0 ring slots left. On Strike at
Karkand a firefight from the Gasstation spawn (a temporary variant of the script) passes; on FuShe
Pass the run passed but no spawn was reached, so only the map's ambient effects (the waterfall's
mist) ran there, and the firefight with artillery was not seen on that map. The D3D9 flavour still
builds (`rend-d3d9-check`).

**Counts and cost** (`--timing`, ms p50 / p95 / p99 / max). Dalian Plant's firefight: up to 898
particles alive, 446 engine instances and 422 converted emitters; `particle update`, `emit` and
`keys` 0.01 to 0.02 at p50 (0.04 max), `scene blended` 0.03 / 0.04 / 0.05 / 0.07, `cpu:particles`
0.20 / 0.28 / 0.34 / 2.05. Strike at Karkand's
fight: up to 138 instances, 122 emitters, 500 particles alive and 56 mesh rows; `particle update`
0.01 / 0.02 / 0.02 / 0.04, `scene blended` 0.02 / 0.04 / 0.09 / 0.38, `cpu:particles`
0.21 / 0.29 / 0.43 / 2.12.
