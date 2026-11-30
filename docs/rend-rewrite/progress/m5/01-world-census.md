# M5.1 World census

Status: see the [index](../m5-world.md).

## Scope

Before building, find out what each M5 system gets from the content and the engine. Read the code
and run the M4.7 maps; extend `tools/rendvk/` with a census script over all 22 levels' archives
where the content answers the question.

- **Trees** (decisions 1, 2). The tree objects per level, their templates and the materials and
  techniques the templates carry (leaf and `tile_` trunk), their triangle and card counts, texture
  sizes and alpha use; `Overgrowth.con`'s settings (view distance and the rest) and
  `OvergrowthShadowmap.raw`. Whether any vanilla level holds generated overgrowth, and whether
  anything in the game image calls the overgrowth after load besides its render (the occlusion
  queries, the editor's exports).
- **Undergrowth** (decision 3). `Undergrowth.cfg`'s materials and types, `Undergrowth.raw`'s size and
  mapping, `Undergrowth.dat`'s meshes; densities, ranges, sway and terrain colour scale; how a
  type's density turns into placements in retail, so the scatter's density means the same amount of
  grass. Which levels ship undergrowth.
- **Roads** (decision 5). Compiled roads per level: meshes, vertex counts, materials and textures,
  their texel density along and across the road, how far above the ground their vertices lie
  against the cluster's heights, and the largest area they cover. That sets the overlay's finest
  texel, its level count and its memory. Editable roads: editor only or not.
- **Decals** (decision 6). Who creates decals and how (`IDecalManager` callers in the game image:
  hits, explosions, footprints), their templates, sizes, lifetimes and counts in a firefight, and
  what they attach to (`DecalObject`: the hit object, its collision face).
- **Particles** (decisions 7, M5.8, M5.9). The engine's calls into `IParticleSystemManager` and the
  particle systems (create, attach, move, stop, query), and whether the engine reads anything back.
  Every vanilla particle template by type (the five instance types, trails, mesh particles, the
  NSA systems): the fields each uses, its curves, its blend, collision, light and texture use. The
  live particle and emitter counts in a firefight (bots, vehicles, artillery).
- **Water** (decision 8). The water statics per level, their materials and extents; the terrain
  object's water settings (`Sky.con`); the sea-water level (M4.1); whether any water lies off the
  sea level (lakes, rivers).
- **Memory and budgets.** From the above, each system's GPU memory on the M4.7 maps and a target for
  it on mid-range GPUs, set before the task that builds it.

## Done when

The notes answer each point with evidence, give each later task its numbers (overlay resolution and
levels, scatter densities and range, particle and decal capacities, budgets), and list the engine
calls each adapter keeps.
