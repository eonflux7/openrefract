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
