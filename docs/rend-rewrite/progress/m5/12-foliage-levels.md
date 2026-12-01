# M5.12 Foliage levels and impostors

Status: see the [index](../m5-world.md). After M5.5.

## Scope

Far trees that stay full and cheap (decision 4).

- **Card thinning.** For parts with the foliage surface, the level generator (`Lod/`) removes whole
  leaf cards rather than simplifying them, and scales the remaining cards up so the covered area
  stays about the same; solid parts (trunks) keep meshoptimizer's simplification. The error a level
  records stays in the scene's terms (M3.8), so the scene chooses levels as before.
- **Impostors.** A variant's chain may end in an impostor: an octahedral atlas of the variant seen
  from a hemisphere (or sphere) of directions, with base colour, cutout, normal and depth, baked on
  the GPU when the content loads and drawn as one quad per instance that blends the nearest views.
  It is lit like the surface it stands for, so it shades with the sun as the mesh does, and goes
  through the air hook (M5.2). It is the
  chain's last level, a part whose geometry is the quad and whose material is the impostor's, so it
  is culled, binned and drawn by the scene like any other level. Generic: any mesh may have one;
  which ones get one is the import's or the content's choice (the trees here). Its depth and cutout
  serve M6's shadow views as well.
- **Crossfade.** Levels change with the dithered crossfade the culling pass chooses (M5.2), tuned
  here so trees do not pop at a level change or at the impostor.
- Memory and bake time against M5.1's budget (32 MB); the bake is cached with the other load caches
  if it is slow.
- Why: M5.1 counts at most about 1,440 trees within 500 m of one spot, at a median 745 triangles at
  lod 0, so the trees' triangles are not M5's load. The levels and impostors pay for M6's draw
  distance and shadow views. This task starts from M5.5's measured tree cost and records what it
  saves against it. Moved after water (2026-11-30): M5.5's trees cost at most 0.26 ms of the scene
  pass at the median, so the task waits until the rest of the world draws.

## Done when

On the M4.7 maps the trees keep their silhouette and density to the view distance, with no visible
pop at level changes in a fly-over, validation-clean; triangle counts, GPU time and impostor memory
recorded against M5.5's.

## Notes

### 2026-12-01 — done

Built as the scope says (README: GPU scene's "More geometries, card thinning and impostors",
Impostors):

- **More geometries per mesh.** A part names its geometry (`Part::geometry`, `MeshDesc::
  extraGeometries`); the culling pass reads each part's index base from its own geometry's row of
  the mesh table, so a level can draw vertices its full detail does not have.
- **Card thinning** (`lod::thinCards`) for the foliage parts with at least 16 cards: each level keeps
  3/4 of the previous level's cards, chosen by a hash so each level is a subset of the one before,
  and scales them about their centres to keep the area. Its error is the median card's radius times
  the growth. Trunks and parts with fewer cards keep meshoptimizer's levels. Dalian Plant's stand:
  birches 22 cards (1 level), the birch clusters 298 (3 levels), the pine cluster 339 (3 levels).
- **Impostors** (`Impostor/`): an 8 by 8 octahedral grid over the upper hemisphere, 48 texels a view,
  two RGBA8 atlases with five mips (1.5 MB an impostor), baked on the GPU the frame after the content
  loads through each model's bake entry, and drawn as the chain's last level at a projected radius
  below 24 pixels. Levels whose error is not below the impostor's are dropped by the import (the
  scene stops at the first level that does not fit), for example 2 of nc_birch_cluster01's 3.
- **Crossfade.** M5.2's dithered crossfade is used as it is; no tuning was needed (below).
- `BF2_REND_VK_LEVEL_PIXELS` (debug) replaces the one-pixel threshold of every chain.

**Checks.** `tools/rendvk/impostors.txt` (new, Dalian Plant's stand from 60 m to 450 m, zoomed and
from above) passes, validation-clean, run three times: as it is, with
`BF2_REND_VK_LEVEL_PIXELS=1000` (impostors at every distance) and with `0.001` (meshes only). The
impostors forced up close keep each tree's place, outline, colour and lighting, blurred at their
48 texels as expected. At the distances where they draw by default, the captures differ from the
meshes-only ones by 0.2 to 0.4 grey levels on average (2,700 to 5,700 pixels by more than 24), the
same as at 60 m and 120 m where no tree is an impostor yet (0.45 and 0.33): within the run-to-run
difference of the swaying trees. The three fly-overs and their tree-less runs pass, validation 0/0.
The pop check is by captures at fixed distances and their differences, not by eye in motion.

**Memory and bake time.** 13 impostors on Dalian Plant (19.5 MB), 21 on FuShe Pass and Karkand
(31.5 MB each), within M5.1's 32 MB but close to it: a map with more vegetation templates would pass
it (M6 may lower the views' size or share atlases). The bakes take 8 a frame over the frames after
the load: 1.2 / 1.5 / 1.3 ms of GPU in all (bake and mips), so no bake cache.

**Cost.** Measured as M5.5 did (release, each fly-over without captures and with
`exec game.lockFps 0`, from `spawn-screen` on, once as is and once with `renderer.drawOvergrowth
0`; run `20261201-133700-m512`). Scene pass (GPU, ms, p50 / p95 / p99 / max) and the GPU scene's
triangles (p50 / max per frame):

| Map, path      | Scene pass (GPU)          | Triangles     | M5.5 triangles |
| -------------- | ------------------------- | ------------- | -------------- |
| Dalian, trees  | 1.57 / 2.36 / 2.58 / 3.24 | 62k / 259k    | 65k / 265k     |
| Dalian, none   | 1.50 / 2.32 / 2.64 / 3.69 | 46k / 188k    | 44k / 188k     |
| FuShe, trees   | 1.92 / 2.89 / 3.23 / 3.81 | 115k / 294k   | 166k / 362k    |
| FuShe, none    | 1.58 / 2.72 / 3.10 / 3.61 | 62k / 170k    | 61k / 168k     |
| Karkand, trees | 1.32 / 1.92 / 2.75 / 3.54 | 89k / 143k    | 93k / 144k     |
| Karkand, none  | 1.18 / 2.05 / 2.53 / 3.56 | 73k / 134k    | 73k / 136k     |

The trees' triangles at the median fall from 21k / 105k / 20k to 16k / 53k / 17k (FuShe Pass's
halved), at the peak from 77k / 194k to 71k / 124k on Dalian and FuShe. Their scene-pass time at the
median is 0.07 / 0.34 / 0.14 ms against M5.5's 0.04 / 0.26 / 0.06, and 0.04 / 0.17 / -0.13 at p95
against 0.12 / 0.38 / 0.05: no saving at the median. The frame is not M5.5's (the lighting gained
horizon and specular occlusion, foliage reflection, decals and water since), and the trees' cost
is still pixel-bound shading of the near crowns, which no level changes; the levels pay for M6's draw
distance and shadow views, as the scope says. Crossfades at the median: 7 / 49 / 14 instances a
frame.

Left for later tasks:

- Impostors do not sway (the mesh levels do); at their distance it does not show.
- The impostors' shadow use is M6's (their depth and coverage are in the atlas).
- Only vegetation templates get an impostor; M6's draw distance decides about others.
