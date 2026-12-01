# M6.7 Point lights

Status: see the [index](../m6-retail-finish.md). After M6.1.

## Scope

Point and spot lights clustered on the froxel grid (M5 decision 16, decision 3).

- A native light list: position, colour (HDR), range, falloff, spot cone, and whether it lights
  lightmapped surfaces; binned into the froxel grid each frame like the decals.
- An adapter in the retail layer that registers the engine's light sources (effect lights from
  muzzle flashes and explosions, the lamps the glow bundles carry) as native lights, converting
  retail's attenuation ranges and colours, and `affectLightmappedObjects` into the flag.
- Every surface, the particles' corners (M5 decision 17) and the water take the lights.
- The meshes' per-object light gather skips retired.

## Done when

Muzzle flashes and explosions light their surroundings in the firefight, Clean Sweep's and Dalian
Plant's lamps light soldiers and vehicles but not the lightmapped surfaces twice; the cost with
Clean Sweep's 107 lamps in view in the notes; validation-clean.

## Notes
