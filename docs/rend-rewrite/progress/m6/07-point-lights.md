# M6.7 Point lights

Status: see the [index](../m6-retail-finish.md). After M6.6.

## Scope

Point and spot lights clustered on the froxel grid (M5 decision 16, decision 3), the placed lamps
shadowed.

- A native light list: position, colour (HDR), range, falloff, spot cone, fade distance and whether
  it casts a shadow; binned into the froxel grid each frame like the decals.
- An adapter in the retail layer that registers the engine's light sources (effect lights from
  muzzle flashes and explosions, the lamps the glow bundles carry) as native lights, converting
  retail's attenuation ranges and colours; the placed lamps cast shadows, the effect lights do not.
- Every light lights every surface, the lightmapped statics and terrain included. The lightmaps'
  red channel (the lamps' baked share) is dropped near the camera and used only beyond the lamps'
  fade distance (retail's 100 m light radius, `updateXpLight`), faded across like the sun's far mask.
- Lamp shadows through M6.5's views and M6.6's shadow function: a cube of 128² faces per point lamp
  (one face for a spot) in a shared atlas, the static casters drawn when the lamp comes within the
  fade distance and kept while it stays; moving casters redrawn only for the nearest lamps whose
  range they enter, within a per-frame budget of faces set here, the static copy used past it.
  Whether the shadow quality setting raises the face size is M6.11's.
- Every surface, the particles' corners (M5 decision 17) and the water take the lights.
- The meshes' per-object light gather skips retired.

## Done when

Muzzle flashes and explosions light their surroundings in the firefight; Clean Sweep's and Dalian
Plant's lamps light the lightmapped surfaces and soldiers and vehicles alike, with no light through
walls, no seam at the fade distance, and soldiers casting lamp shadows; the cost with Clean Sweep's
107 lamps in view (lights, atlas memory, faces redrawn per frame) in the notes; validation-clean.

## Notes
