# M4: Terrain

Goal and done condition: see [PLAN.md](../PLAN.md).

Each task has a file in [m4/](m4/) with its scope, its done condition and its notes. Status lives
only in the table below: `todo`, `active`, `done` or `dropped`. Tasks are listed in the order they
are worked; "After" names the tasks whose results each one builds on, as its scope states, so a
task can move as long as those come first.

## Tasks

| ID   | Task                                             | Status | After      |
| ---- | ------------------------------------------------ | ------ | ---------- |
| M4.1 | [Terrain census](m4/01-terrain-census.md)        | todo   |            |
| M4.2 | [Height import](m4/02-height-import.md)          | todo   | M4.1       |
| M4.3 | [World-space layers](m4/03-world-layers.md)      | todo   | M4.1       |
| M4.4 | [CDLOD traversal](m4/04-cdlod-traversal.md)      | todo   | M4.2       |
| M4.5 | [CDLOD draw](m4/05-cdlod-draw.md)                | todo   | M4.3, M4.4 |
| M4.6 | [Retail terrain out](m4/06-retail-terrain-out.md) | todo   | M4.5       |
| M4.7 | [Close](m4/07-close.md)                          | todo   | all        |

## Decisions

Owner decisions of 2026-11-29. The full entries, dated, are in the
[README's decisions](../README.md#decisions); tasks cite them by number.

1. **Heights come from the engine's heightmap cluster.** The retail layer copies them from
   `world::IHeightmapCluster`, which `heightmap.con` fills for physics and AI, into native height
   textures. The drawn ground is the ground physics uses, and the heights are not parsed twice.
2. **CDLOD with a GPU quadtree.** A compute pass walks the quadtree per view, culls the nodes and
   chooses their levels; one indirect draw of a shared grid mesh, morphed in the vertex shader.
3. **World-space terrain layers.** The native terrain takes whole-terrain textures sampled by world
   position (heights, normals, macro colour, layer weights, variation strength, baked shadow and
   occlusion); it knows no patches or tiles. The retail import stitches the patches' maps into them.
   The number of layers is not fixed (the import fills vanilla's six), and macro colour and
   variation strength are optional, so content with full PBR layers leaves them out. The surface's
   shading stays as M3.10 made it; only its inputs change from per-tile to world-space. A virtual
   texture can later sit behind the same sampling if content outgrows plain textures.
4. **Height regions at mixed resolution.** The native terrain takes a list of height regions, each
   a world rectangle with its own sample spacing and a priority, its edges on node boundaries. Each
   node reads the finest region that covers it whole; one traversal and one draw cover them all.
   Where regions meet, the finer side's edge vertices take the coarser side's spacing and heights, so
   there are no cracks. The retail import gives two: the primary, and the ring merged into one coarse
   region over the whole terrain.
5. **Retail lightmaps become a world-space input.** Stitched like the other maps, as generic baked
   shadow and occlusion inputs that M6 keeps, replaces or drops (M3 decision 13 stands).
6. **Normals from the heights, on the GPU.** Computed once at load into a normal texture, since CDLOD's
   vertex density changes with distance and per-vertex normals would pop.
7. **Built for several views.** The traversal takes a view and writes a node list per view, so M6's
   shadow cascades reuse it; M4 draws only the main view.
8. **The height and normal textures are shared resources.** Bindless, with their world mapping
   documented, so M5's vegetation, decals and roads sample them; no separate query system.
9. **Far terrain waits for M6.** The draw distance stays the engine's far plane until M6 sets it with
   the fog.
10. **The layer fade has its own distances.** Set by content or the quality settings, not by any
    geometry's level of detail (retail's culler in M3.10, or the CDLOD ranges): the fade is texture
    detail, so changing the level-of-detail ranges leaves the ground's look alone.

## Summary

Written when the milestone closes.

## Notes

Milestone-wide notes. Each task's notes are in its own file.

### 2026-11-29 — M4 plan

Starting points, from M3 and a first read (nothing run yet; M4.1 checks it):

- `heightmap.con` drives `addHeightmap`, `setSize`, `setBitResolution` and `loadHeightData` into
  `world::HeightmapCluster` (`Physics/HeightmapConsole.cpp`, `Physics/HeightmapCluster.cpp`); the
  cluster has a secondary scale (`getSecondaryScale`). Whether the client runs it for the ring as
  well as the primary is the first question for M4.1. If it does not, M4.2 reads the ring's files in
  the import layer and the primary still comes from the cluster.
- Readers of the terrain outside the terrain's own drawing, from a first search: the sky dome
  (`Geom/SkyDome.cpp`), the light manager (`Geom/XpLightManager.cpp`), overgrowth
  (`Geom/Overgrowth/OverGrowth.h`) and the lightmap generator read the engine's cluster, not the
  retail `Terrain`. The camera's height above the terrain, which the terrain walk reads, comes from
  `applyFrameConstants`'s CPU half. M4.1 completes the list.
- M3.10 left the terrain surface taking a tile's maps with each draw, and its layer fade tied to the
  retail culler's LOD 0 morph distances. M4.3 changes the first, M4.5 the second (decision 10).
- A review of this plan against the layering rule (same day) replaced "a fine centre and a coarse
  ring" with height regions and a rule for their edges (decision 4), unfixed the layer count and made
  macro colour and variation optional (decision 3), and gave the fade its own distances (decision 10).
