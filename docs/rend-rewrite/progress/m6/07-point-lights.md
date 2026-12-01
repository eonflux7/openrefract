# M6.7 Point lights

Status: see the [index](../m6-retail-finish.md). After M6.6.

## Scope

Point and spot lights clustered on the froxel grid (M5 decision 16, decision 3), physically
modelled, every one able to cast a shadow.

- A native light list: position, colour (HDR), intensity in candela, source radius, range, spot
  cone, fade distance, shadow face size and shadow priority; binned into the froxel grid each frame
  like the decals.
- The model: inverse-square falloff windowed smoothly to zero at the range, sphere lights (a
  representative point for the specular, the radius bounding the falloff near the source), the
  sun's BRDF (Lambert and GGX), a smooth spot cone.
- An adapter in the retail layer that registers the engine's light sources as native lights: the
  effect lights (muzzle flashes, explosions, missile ignition, backblast, burning wrecks) and the
  lamps the glow bundles carry. Colours keep retail's chromaticity; each light's intensity matches
  retail's illuminance relative to the sun's conversion (`scene::retailLux`) at half its range,
  the range retail's outer attenuation; the source radius chosen per kind (a few centimetres for a
  muzzle flash, the fireball for an explosion). Effect lights reach the whole draw range, not
  retail's 200 m at most.
- Every light lights every surface, the lightmapped statics and terrain included. The lightmaps'
  red channel (the lamps' baked share) is dropped near the camera and used only beyond the lamps'
  fade distance (retail's 100 m light radius, `updateXpLight`), faded across like the sun's far mask.
- Shadows through M6.5's views and M6.6's shadow function, penumbras from the source radius: a cube
  per point light (one face for a spot) in a shared atlas of 128² faces, 64² for muzzle flashes.
  Faces of static casters are drawn once for a light that stays put (lamps, explosions, burning
  wrecks) and kept while it lives in range; moving casters, and every caster of a muzzle flash,
  are redrawn within one per-frame budget of faces set here, in this order: the player's own
  first-person muzzle flash, explosions, the nearest third-person muzzle flashes, lamps a moving
  caster entered. Past the budget a light lights unshadowed (a lamp with its static faces). A
  muzzle flash leaves out the shooter's own soldier and weapon and sits just ahead of the muzzle;
  the first-person meshes never cast but take the lights.
- Every surface, the particles' corners (M5 decision 17) and the water take the lights.
- The meshes' per-object light gather skips retired.

## Done when

Muzzle flashes and explosions light and shadow their surroundings in the firefight, the player's
own flash included, with no light through walls; Clean Sweep's and Dalian Plant's lamps light the
lightmapped surfaces and soldiers and vehicles alike, with no seam at the fade distance and soldiers
casting lamp shadows; a measured lit surface matches retail's ratio to the sun at half range for a
lamp, a muzzle flash and an explosion; the cost with Clean Sweep's 107 lamps in view and in the
firefight (lights, atlas memory, faces redrawn per frame) in the notes; validation-clean.

## Notes
