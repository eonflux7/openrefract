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

### 2026-12-01 — done

**What landed** (README, Point lights): `Lights/Lights.{h,cpp}` picks, plans, uploads and bins the
frame's lights and draws their faces; `Lights/Blocks.h` holds `LocalLight`, `LocalFace` and the
frame constants' `LocalLightFrame`; `Shaders/locallight.slang` the walk, the falloff and the shadow,
`lighting.slang` the sphere-light BRDF (`preparePoint`, `shadePoint`), `lightatlas.slang` the
cached-to-live copy and the debug inset, `locallightcheck.slang` the measurement. The GPU scene gained
settled casters (`kSettleSeconds`, `takeCasterChanges`, `movingCasters`, `sphere`, `layer`) and local
views (`setLocalViews`, `cull.slang`'s `csLocal`, `drawLocal`, `kLocalDepthPass` entries `vsLocal` and
`psLocal` in the standard, foliage and static-layers surfaces); the device requires
`shaderClipDistance`. Every receiver takes the lights: `meshShade`, the ground, the water (reflection
and foam), the particles' corners and the overlay (through the scene camera's grid). The terrain
surface gained a baked light channel (`TerrainSurface::bakedLight`, one more row), which its import
fills from the lightmaps' red, so the ground has no seam at the fade distance either. The retail side
is `Adapter/Lights.cpp`; the per-object gather skips of the three mesh types are gone.

**Choices made here.**
- The live slots are an atlas of their own, sized for the budget, so the copy is a draw from the
  cached atlas into it (a depth-writing quad), not a copy inside one image (README decision note).
- One face size per atlas: muzzle flashes take the quality's (the 64² the decision allows is unused).
- Lamps are told by `castsStaticShadow`: the census showed every light template, the lamps included,
  as dynamic. A lamp's fixture (the meshes of the objects above it) is left out of its faces like a
  flash's carriers; Dalian Plant's glow lamps turned out to be interior lamps, lighting the huts'
  insides (seen through doors and windows), as their red channel does.
- A cached light that only shrinks (a fading explosion, whose range the engine shrinks) keeps its
  cache; one that moves or grows is drawn again.
- A cached effect light whose faces are not ready yet is drawn live if the budget allows, else
  unshadowed; a lamp is not listed until its faces are drawn.
- Local views take no size cull and no fade; the level from the light with the face's pixel scale.
  Their bins have eight times the camera's space; an overflow (read back) redraws every cached face.
- Spots take their cone angles as full angles (the wider the outer). Only one vanilla template is a
  spot (`lightobject2_lightsource`).
- The terrain's baked point light uses the statics' conversion (single-point colour times the sun's
  lux); retail's terrain shader scales its point colour by constants not read here.

**Checks.** `tools/rendvk/lights.txt` (Dalian Plant: four lamp views, the fade at 95 and 105 m, three
shots with the own flash, a grenade), `lights-debug.txt` (the same with the atlas inset and the cell
tint), `lights-cleansweep.txt` (Clean Sweep's hangar baselights, the fade, the base from above),
`lights-lamps.txt` (two lamp views). Runs `20261201-223204-lights+lights-debug` and
`20261201-223032-lights+lights-cleansweep`, RelWithDebInfo with validation: validation 0/0, no local
draws dropped. The own muzzle flash lights the ground before the soldier (`shot-down`); the grenade
lights the alley it lands in and not the side of the wall the soldier stands on (`throw-f`); the huts'
lamps light their insides; Clean Sweep's baselights (3 m range under the hangar roofs) light the roof
structure; the captures at 95 and 105 m show no seam. The cell tint shows each lamp binned where its
sphere reaches. Calibration, measured on the GPU by the shading's own functions at half the range
(`lights: measured`): houselight_big 19099 cd/m² against retail's 19099, em_muzz_m4 18144 against
18144, em_exp_grenade 28910 against 28910, baselight 19099 against 19099: ratio 1.0000 each. Not
checked: a light seen through a wall in a full firefight (the scripted fight is short), spots (no
vanilla level places `lightobject2` near the scripts' views), and moving casters in lamp faces beyond
the counts (`lights live faces` up to 24 at Clean Sweep's base, its flags and vehicles).

**Cost at 1080p**, Release, RTX 2060, `--timing` per quality (runs `20261201-223434` low,
`-223556` medium, `-223708` high, `-223820` ultra, `lights-cleansweep+lights`), GPU ms per frame,
p50 / p95 of the held views:

| Quality | Atlases | Clean Sweep base (12-13 lamps listed): scene | ground draw | Dalian lamps: scene | Dalian shots: scene |
| ------- | ------- | -------------------------------------------- | ----------- | ------------------- | ------------------- |
| low     | none                  | 8.98 / 9.36   | 5.96 / 6.12 | 10.24 / 12.18 | 10.48 / 10.94 |
| medium  | 16 MB + 0.2 MB live   | 10.17 / 10.39 | 6.65 / 6.82 | 11.03 / 13.33 | 11.92 / 12.47 |
| high    | 32 MB + 1.9 MB live   | 10.00 / 10.33 | 6.53 / 6.76 | 10.99 / 13.44 | 11.22 / 12.00 |
| ultra   | 64 MB + 3.8 MB live   | 10.50 / 10.92 | 7.10 / 7.39 | 11.04 / 13.39 | 10.60 / 11.19 |

The shading is most of it: about 1 to 1.5 ms of the scene pass with 12 shadowed lamps in view, some
0.1 ms a light. The faces cost little: the whole ring's first draws after the cut (156 faces at Clean
Sweep) 0.23 to 0.26 ms in one frame, a frame's live faces at most 0.09 ms, the batched cull at most
0.06 ms, the binning 0.01 ms. The shots' scene numbers vary with the bots more than with the quality.
Left for M6.12: the per-light shading cost (a cheaper shadow where the light is far, fewer filter
taps for small penumbras), and the movers counted on Clean Sweep (about 120, flags and props that
animate), which keep lamps' faces live.
