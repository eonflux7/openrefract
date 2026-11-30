# M5.11 Particle import

Status: see the [index](../m5-world.md). After M5.10.

## Scope

The vanilla effects through the native particles (decision 7).

- **The import.** Every vanilla particle template M5.1 lists becomes a native emitter description:
  the five instance types, trails as ribbons, mesh particles as mesh draws, the NSA systems. Where a
  template uses something the native emitter lacks and the effect needs it, the retail layer
  converts it into native terms (a curve, a force, a spawn mode); the native system gets no field for
  retail's sake. What is not converted is listed in the notes.
- **The adapter.** `IParticleSystemManager` and the particle systems the engine creates implemented
  over native emitter instances: creation, attachment, placement, stop, the engine's queries
  answered from the emitters' CPU state as M5.1 finds they must be, and level unload. Retail's CPU
  simulation is not run.
- First-person effects (muzzle flashes, the held weapon's smoke) through the overlay.

## Done when

On the M4.7 maps a firefight with bots, vehicles and artillery shows the vanilla effects
(explosions, smoke, muzzle flashes, trails, debris, dust), validation-clean, with live counts and GPU
time recorded, and a reload leaving no emitter or pool behind.
