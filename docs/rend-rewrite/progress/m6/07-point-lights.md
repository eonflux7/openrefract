# M6.7 Point lights

Status: see the [index](../m6-retail-finish.md). After M6.6.

## Scope

Point and spot lights clustered on the froxel grid (M5 decision 16, decision 3, settled before this
task: README decisions, 2026-12-01, Point lights).

- **The light list** (native): position, colour (HDR), intensity in candela, source radius, range,
  spot cone, a baked-fallback flag, shadow face size and shadow priority. Uploaded from the CPU each
  frame and binned into the froxel grid like the decals, 512 at most; the frame carries the fade
  distance of the baked fallback.
- **The model:** inverse-square falloff windowed smoothly to zero at the range, sphere lights (a
  representative point for the specular, the radius bounding the falloff near the source), the
  sun's BRDF (Lambert and GGX), a smooth spot cone.
- **The adapter** (retail layer) registers the engine's light sources as native lights: the effect
  lights (muzzle flashes, explosions, missile ignition, backblast, burning wrecks) and the lamps the
  glow bundles carry. Colours keep retail's chromaticity; each light's intensity matches retail's
  illuminance relative to the sun's conversion (`scene::retailLux`) at half its range, the range
  retail's outer attenuation; the source radius chosen per kind (a few centimetres for a muzzle
  flash, the fireball for an explosion). Lamps carry the baked-fallback flag. A muzzle flash names
  its shooter's soldier and weapon (through the light's parents) to leave out of its faces, and sits
  just ahead of the muzzle.
- **The fade:** lamps stay in the list while their sphere reaches within the fade distance (retail's
  100 m light radius, `updateXpLight`); each pixel weights the baked-fallback lights by a fade from
  its own distance and the lightmaps' red channel by its complement, so there is no gap or double
  light at the seam.
- **Local views** (the graphics layer and the GPU scene): cube faces (one face for a spot of 90° or
  less) culled in one batched dispatch per frame, the light's sphere first, then each face's frustum;
  the level of detail and the range from the light's position, no fades; up to four instances left
  out per view; no ground. Faces drawn into viewports of one D32F atlas with a guard band, so the
  filter never crosses a face's edge.
- **The cache:** an instance is settled once its transform has not changed for about a second. A
  light's cached faces hold its settled casters, drawn when the light comes within about 120 m (a
  lamp) or when it starts (an explosion, a burning wreck), from a budget of first draws of their own,
  nearest first; spawning and loading draw the whole ring at once. A cached caster that moves, hides
  or goes away has the faces its old and new bounds touch redrawn once, and again once it settles.
  Slots are freed when a light leaves the ring or dies.
- **The redraws:** a face with moving casters this frame (and every face of a muzzle flash) gets a
  live slot: its cached slot copied in, the movers drawn over it; the shading reads the live slot.
  One per-frame budget of these, in order: the player's own first-person muzzle flash, explosions,
  the nearest third-person muzzle flashes, lamps a moving caster entered. Past the budget a light
  lights with its cached faces (a muzzle flash, which has none, unshadowed). The first-person meshes
  never cast but take the lights.
- **The receivers:** every surface, the ground, the water (per pixel), the particles' corners (one
  comparison per light, M5 decision 17) and the overlay's meshes (their world position in the scene
  camera's grid) take the lights. Filtering is M6.6's shadow function with the light's size and fewer
  taps (8 search, 12 filter), the search skipped where the widest penumbra is under two texels.
- **Per lighting quality** (wired to the video options in M6.11; the numbers M6.12's to tune): low,
  the lamps from the red channel everywhere and no effect lights (retail's low); medium, lamps at
  runtime with 64² faces, effect lights to 100 m, a 2048² atlas, 8 faces redrawn a frame; high, 128²
  faces, effect lights to 200 m, a 4096 x 2048 atlas, 24 faces; ultra, 128² faces, effect lights to
  the draw range, a 4096² atlas, 48 faces. Until M6.11, `BF2_REND_VK_LIGHTS=low|medium|high|ultra`
  (high by default).
- A debug view of the atlas next to M6.5's depth inset, and of the lights per froxel cell.
- The meshes' per-object light gather skips retired.

## Done when

Muzzle flashes and explosions light and shadow their surroundings in the firefight, the player's
own flash included, with no light through walls; Clean Sweep's and Dalian Plant's lamps light the
lightmapped surfaces and soldiers and vehicles alike, with no seam at the fade distance and soldiers
casting lamp shadows; a measured lit surface matches retail's ratio to the sun at half range for a
lamp, a muzzle flash and an explosion; the cost with Clean Sweep's 107 lamps in view and in the
firefight (lights, atlas memory, the batched cull, first draws and faces redrawn per frame, the
shading's cost per light) in the notes, per lighting quality; validation-clean.

## Notes
