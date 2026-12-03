# M4: Terrain

Goal and done condition: see [PLAN.md](../PLAN.md).

Each task has a file in [m4/](m4/) with its scope, its done condition and its notes. Status lives
only in the table below: `todo`, `active`, `done` or `dropped`. Tasks are listed in the order they
are worked; "After" names the tasks whose results each one builds on, as its scope states, so a
task can move as long as those come first.

## Tasks

| ID   | Task                                             | Status | After      |
| ---- | ------------------------------------------------ | ------ | ---------- |
| M4.1 | [Terrain census](m4/01-terrain-census.md)        | done   |            |
| M4.2 | [Height import](m4/02-height-import.md)          | done   | M4.1       |
| M4.3 | [World-space layers](m4/03-world-layers.md)      | done   | M4.1       |
| M4.4 | [CDLOD traversal](m4/04-cdlod-traversal.md)      | done   | M4.2       |
| M4.5 | [CDLOD draw](m4/05-cdlod-draw.md)                | done   | M4.3, M4.4 |
| M4.6 | [Retail terrain out](m4/06-retail-terrain-out.md) | done   | M4.5       |
| M4.7 | [Close](m4/07-close.md)                          | done   | all        |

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
   variation strength are optional, so content with full PBR layers leaves them out. Each texture
   carries its own origin and texel spacing. The weights are a texture array in the content's
   format, with a table naming each layer's slice and channel; they sum to 1, which the importer
   ensures. The textures have a budget of 64 MB at vanilla's density, a target and not a limit
   (amended after M4.1). The surface's shading stays as M3.10 made it apart from its far values
   (decision 11); its inputs change from per-tile to world-space. A virtual texture can later sit
   behind the same sampling if content outgrows plain textures, or the quality settings scale them
   down.
4. **Height regions at mixed resolution.** The native terrain takes a list of height regions, each
   a world rectangle with its own sample spacing and a priority, its edges on node boundaries. Each
   node reads the finest region that covers it whole; one traversal and one draw cover them all.
   Where regions meet, the edge takes the coarser side's spacing and the finer side's heights: the
   coarser side's edge vertices take the finer side's heights there, and the finer side's edge
   vertices between them lie on the line between those, so there are no cracks (amended after
   M4.1). The retail import gives two: the primary, and the ring merged into one coarse
   region over the whole terrain. A region also states how its grid squares split into triangles,
   so the drawn ground can match the ground its source uses; the retail import gives the cluster's
   split (M4.1). The quadtree's roots form a uniform grid whose size the native terrain chooses so
   that every region's edges fall on node boundaries (amended after M4.1).
5. **Retail lightmaps become a world-space input.** Stitched like the other maps, as generic baked
   shadow and occlusion inputs, as the meshes take them. The shadow channel is temporary and gives way
   to cascaded shadows in M6 (M3 decision 13); M6 decides only on occlusion.
6. **Normals from the heights, on the GPU.** Computed once at load into a normal texture, since CDLOD's
   vertex density changes with distance and per-vertex normals would pop.
7. **Built for several views.** The traversal takes a view and writes a node list per view, so M6's
   shadow cascades reuse it; M4 draws only the main view.
8. **The height and normal textures are shared resources.** Bindless, with their world mapping
   documented, so M5's vegetation, decals and roads sample them; no separate query system.
9. **Far terrain waits for M6.** The draw distance stays the engine's far plane until M6 sets it with
   the fog.
10. **The layer fade has its own distances.** Set by content or the native quality settings (the
    engine's terrain quality maps onto them; the retail import drops no layers for it), not by any
    geometry's level of detail (retail's culler in M3.10, or the CDLOD ranges): the fade is texture
    detail, so changing the level-of-detail ranges leaves the ground's look alone.
11. **The layers fade to far values of their own.** Each layer has a far colour and a far roughness,
    which the fade takes it towards, weighted like the layer; by default the layer's mean colour (its
    colour texture's last mip times its factor) and its roughness. Without a macro colour the far
    ground is then the layers' average, not white. The retail import sets far colour 1 and the
    terrain's far roughness, so retail's layers fade into the macro colour as in M3.10.

## Summary

M4 is done. The terrain is drawn from the engine's heightmap cluster, the ground physics uses: the
primary and the ring as two height regions at mixed resolution, joined without cracks by the edge
rule. A CDLOD quadtree is walked on the GPU per view, and the ground is drawn with one multi-draw of
a shared grid, at the heightmap's full resolution near the camera. Normals are computed from the
heights on the GPU. The surface shades as M3.10 made it from whole-terrain textures sampled by world
position, which the retail import stitches from the patches' maps, and its layers fade to far values
of their own over distances of their own. Retail's patch geometry, LOD tables and culler are out of
the Vulkan build. Dalian Plant, FuShe Pass and Strike at Karkand fly over and walk at eye height
validation-clean with synchronization validation; the draw check found no drawn vertex or triangle
off the physics ground and no crack in 22,500 frames; a reload leaves no terrain resource behind
(M4.7).

What was learned and what it changes:

- **The physics ground, drawn.** Drawing the cluster's heights at their own spacing and split makes
  the drawn ground the ground physics and AI use, checked vertex by vertex (M4.5), not a separate
  mesh that approximates it. Where retail's ring drew nothing (Dalian Plant's west edge), the ground
  now draws the cluster's ring.
- **Retail behind one layer, again.** The native terrain knows height regions, world-space textures
  and a surface; patches, ring slots, the lightmaps' layout and the quality setting's retail meaning
  live in the import and the adapter (M4.6), which replaced the retail terrain's units rather than
  gating them.
- **Memory.** 43 MB on the 2048 m maps and 15 MB on Karkand, inside the 64 MB target; the normals'
  mips make heights and normals twice M4.1's estimate.
- **GPU cost.** The ground's draw is 0.5 to 0.7 ms at the median at 1280x800 on an RTX 2060, most of
  the scene pass, and the median frame's GPU time is about twice M3.13's. It is the largest single
  cost in the frame now, recorded for M6's frame budget with its own timing span.
- **One-off frames.** M3.13's single slow frames in the world half's CPU side are still there and
  longer (up to 26.6 ms in one run), outside the terrain; M6's frame budget is where they are
  explained.
- **Still missing**, all planned: roads, decals, vegetation and water on the ground (M5); far terrain
  and the draw distance (M6, decision 9); shadow cascades reusing the per-view walk (M6, decision 7).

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
- A second review (same day) found that M3.10's fade goes to neutral white (`terrainsurface.slang`),
  so content without a macro colour would fade to white far away: decision 11 gives the layers far
  values. It also made the regions' triangle split a region property (decision 4), set the shadow
  channel's end (decision 5), stopped the quadtree subdividing past a region's own spacing (M4.4),
  and moved two open questions into M4.1 (what lies under the primary, the weights' format). It
  checked and kept the variation term (a general overlay; its retail values are set by the import)
  and M4.3's draw on the patch geometry (only the surface's inputs change, and the stitching is
  checked against M3.13's screenshots).

### 2026-11-29 — M4.1 review

A review of M4.1's findings against the layering rule kept the edge rule's amendment (the finer
region's heights win whatever the content) and the census's retail facts, which reach the native
terrain only as region parameters. It took BC1 out of the native weights' description (a layer
table, any format, normalised weights), made the 64 MB a target rather than a limit, made the root
grid's size the native terrain's choice (decision 4), moved the terrain quality setting to native
quality (decision 10), gave each world-space texture its own origin and spacing (decision 3), and
added to M4.2 a check of the retail ring's drawn heights against the cluster's.
