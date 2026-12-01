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
