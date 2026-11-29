# M4.1 Terrain census

Status: see the [index](../m4-terrain.md).

## Scope

Before building, find out what the new terrain gets from the engine and what still depends on the
retail terrain. Read and run:

- Whether the client fills `world::HeightmapCluster` from `heightmap.con` with the primary heightmap
  and the secondary ring, and with what sizes, bit resolution, scales (primary and secondary),
  positions and sea-water level, on the M3.13 maps. Whether the heights stay in memory for the
  level's life and whether anything changes them after load.
- The cluster's world mapping: where a grid sample sits in world space, for the primary and for the
  ring, and how `getHeightInWorldCoords` interpolates between samples (the shape the drawn ground
  must match), and which diagonal splits each grid square into the triangles physics uses.
- Whether the primary's rectangle falls on node boundaries of a quadtree over the merged ring, or
  what the import must pad or align so the two regions' edges sit on node boundaries (decision 4).
  Whether the ring's data covers the area under the primary; if not, the import fills it by
  downsampling the primary, since nodes that straddle the primary's edge read the coarse region.
- The patches' maps on every vanilla level that loads in single player: colour, detail, low-detail
  and lightmap sizes per patch, their border texels, and the layer masks. That sets the stitched
  textures' sizes and how the import removes the borders (M4.3). From them, the stitched textures'
  memory on each level, and a budget for them that suits mid-range GPUs, set before M4.3. The
  layer weights' format follows from it: a texture array of weights, or the strongest few layers as
  indices and weights, weighed on memory and on filtering across the stitched patches' edges.
- Every reader of the retail `Terrain`, its patches, its LOD tables or its culler outside the
  terrain's own drawing: the camera's height above the terrain, the engine's calls into the terrain
  object, overgrowth, decals, roads, water and anything else. Each one is either kept by the engine
  adapter in M4.6, moved to the cluster, or belongs to a later milestone.

## Done when

The notes answer each point with evidence, and say whether M4.2 takes the ring from the cluster
or from the files, what lies under the primary, the triangle split, what M4.6 must keep, and the
stitched textures' budget and the weights' format.

## Notes

### 2026-11-29 — done

Evidence: the code named below; `tools/rendvk/terrain_census.py` (new) over all 22 levels'
`server.zip` and `client.zip` (heightmaps placed as the cluster places them, `terraindata.raw`'s
header, every patch map's DDS header, decodes for the edge and weight checks); and a temporary load
log in the Vulkan terrain import (not committed) on the three M3.13 maps: the cluster's tiles, sample
heights through `getHeightInWorldCoords`, and every patch's layer mask and maps. Runs: Dalian Plant
`reload.txt` (0 validation errors over 6,019 presents), FuShe Pass and Strike at Karkand load-only
(75 s), no `[FRONTIER]` or crash.

**The client fills the cluster, primary and ring.** Every image mounts `server.zip` and runs the
level's `Init.con` (`GameLogic.cpp`), whose game branch runs `Heightdata.con` before `Terrain.con`.
The cluster is a process-wide singleton (`PhysicsModule`, flag 1). Every `Heightdata.con` begins with
`heightmapcluster.create HeighmapCluster` (sic), which matches no class and so registers nothing.
`GameLogic::unload` and `reset` call the cluster's `reset`, which releases the tiles, and the next
`Heightdata.con` adds new ones. The reload run shows the same cluster with a new primary. Only
`HeightmapEditable` (editor image) writes heights after load, so the heights stay fixed for the
level's life, and they are complete when the terrain loads.

On every vanilla level the cluster is 3 by 3 sectors: the primary in sector (0, 0), 16-bit, and 8 ring
tiles of 257 by 257, 8-bit. 20 levels have tiles of 2048 m (a 1025 primary at 2 m, the ring at 8 m),
and Strike at Karkand and Operation Blue Pearl have tiles of 1024 m (513 at 2 m, the ring at 4 m). The
ring's height step is the primary's times 256 (Dalian Plant 0.00640869 and 1.64063), so a ring
sample is about a primary sample's high byte. The 16-bit samples are clamped to 0xFF00 at load. The
sea-water level is set per level (20 to 167 m).

**World mapping.** The sample at column c and row r of the tile in sector (sx, sz) lies at
x = sx × T + (c − (n − 1) / 2) × scale.x, z likewise, where T is `setHeightmapSize` (world units) and n
the tile's size; its height is the sample × scale.y. Each tile spans exactly T, its edge samples
included, and the terrain spans [−1.5 T, 1.5 T). Rows run along z: sample (c, r) is at r × n + c. A
point picks its tile by the half-open test of `getHeightmapInWorldCoords`, so x = T / 2 belongs to the
next sector. `getHeightInWorldCoords` returns 0 from 1.5 T on, where `isInsideHeightmapCluster`
still says inside. The retail `getLow/HighBoundary` getters multiply the position by the scale and
are wrong for the ring (−17408 for sector −1 on Dalian Plant), so the import does not use them.

**Interpolation and triangle split.** Every grid square of every tile is split by the diagonal from
(x + 1, z) to (x, z + 1); no alternation. Where the fractions satisfy fx + fz < 1 the height is the
plane through (x, z), (x + 1, z) and (x, z + 1), and otherwise the plane through (x + 1, z + 1),
(x + 1, z) and (x, z + 1) (`Heightmap::getHeightInLocalCoords`,
`getTriangleAndNormalAndMaterialInLocalCoords`, `getSquareInLocalCoords`). This is the split the
retail import states for both regions.

**Seams between the tiles.** Neighbouring tiles each hold the shared edge's samples, and they
disagree. Ring against ring the steps are under 9 m on 19 levels (Sharqi Peninsula 12 m, Midnight
Sun 38 m, Blue Pearl 121 m). The ring's inner edge against the primary's edge is under 6 m on 13
levels but differs a lot on some: up to 147 m on Midnight Sun (13 % of the seam's samples over 20 m),
74 m on Taraba Quarry (7.5 % over 20 m), 114 m on Blue Pearl, 27 m on Dragon Valley, all above the
sea; Operation Clean Sweep's 162 m is one spike sample in the primary's edge. Physics has the step: it reads the primary up to
T / 2 and the ring from there (FuShe Pass: 189.5 m at x = 1023.5, 187.5 m at 1024).

This bears on decision 4's edge rule. As written, the finer side's edge vertices take the coarser
side's heights, which would move the primary's outermost row by up to 147 m from the ground physics
uses. The other way round costs little: the coarser side takes the finer side's heights at their
shared vertices, and the finer side's edge vertices between them lie on the line between those
(the coarse spacing). The primary's edge then strays from its own samples by at most 4.7 m
(p99 under 0.9 m on every level), apart from Clean Sweep's spike sample (163 m) and 7.4 m on Songhua
Stalemate; the ring's first cell, outside the playable area, takes up the step. No crack
either way. The owner adopted this amendment (decision 4, README decisions).

**Under the primary, and the quadtree.** The ring has no tile in sector (0, 0), so no ring data
lies under the primary. M4.2 takes the ring from the cluster and fills the coarse region's centre by
downsampling the primary (every 4th sample, every 2nd on the 1024 m levels; the primary's own
heights stray from that coarse ground by p99 0.5 to 2.3 m). A single quadtree root over the merged
ring (3 T) never puts a node edge on the primary's edge (±T / 2 is a third of the root, not a dyadic
fraction). Two ways fit: a 3 by 3 grid of roots of size T, the primary being the centre root, or
one root of 4 T centred on the origin with the outer half-sector of padding culled (the primary's
edges then sit on the T / 2 level). The root grid needs no padding, and no node straddles the
primary's edge, so nothing would read the coarse region under the primary; it is filled anyway. M4.4
chooses. With the regions' spacing, a node stops subdividing at 2 m in the primary and at 8 m (4 m
on the 1024 m levels) in the ring.

**The patches' maps.** Patches are 128 grid squares (256 m), 8 by 8 on the 2048 m levels and 4 by 4
on the 1024 m ones. Per patch:

| Map                     | Size and format                                           | Mips | Present |
| ----------------------- | --------------------------------------------------------- | ---- | ------- |
| colour `tx%02ix%02i`    | 512 DXT1 (Midnight Sun: some 256)                         | full | patches with detail layers |
| detail `_1`             | 256, DXT1 or uncompressed RGB 5:6:5 (`RGB16`)             | 1    | patches with detail layers |
| detail `_2`             | 256 RGB 5:6:5                                             | 1    | patches with a layer of index 3 or more |
| low detail              | 256 DXT1                                                  | full | patches with detail layers |
| lightmap                | 512 DXT1 (Dragon Valley, FuShe Pass: a few 128; Midnight Sun: some 256) | full | every patch |
| ring colour `tx_s%i`    | 512 DXT1, one per ring tile (4 m or 2 m a texel)          | full | per ring slot (Blue Pearl: 3 of 8) |
| ring low detail `tx_s%i`| 256 DXT1                                                  | full | as the ring colour |

`terraindata.raw`'s detail map size (512) is not the files' (256). The patches without maps are
those without detail layers (Dalian Plant 13, Gulf of Oman 14, Sharqi Peninsula 30), and every one of
them lies wholly under the sea: sea floor. They have a lightmap and a mask of 0x40 only.

**Border texels.** The maps carry no duplicated border. Retail draws each patch map across the patch
with its outer texel centres on the patch's edges (`COLORLIGHTTEX` = (w − 1) / w and 1 / 2w,
`TerrainDraw.cpp`), but the lightmap generator writes texel i at the patch's minimum plus
i × extent / w (`TerrainLightSampler::getSamples`; its half-step of 1 / 2w is not scaled by the
extent), so the last texel lies one texel short of the next patch's first. The census's edge check
agrees: a patch's last line differs from its neighbour's first by 0.3 to 0.8 of the difference
across a compression block boundary inside one map on most levels (lightmaps 0.39 to 0.80 on all),
and by more on a few (colour on Daqing Oilfields and Road Rage, colour and detail on Wake Island and
Blue Pearl), never by nearly nothing, as a duplicated border would. So the import keeps every texel and drops none: a stitched map is the patch count
times w per side (4096 for colour and lightmaps on the 2048 m levels, 2048 for the 256 maps), a power
of two, and the DXT1 maps stitch by copying their blocks, mip by mip, with no decode or re-encode,
down to the mip where a patch is one block. Placed as the generator places them (texel k at the
terrain's minimum plus k × spacing) the lightmaps are exact; the colour, detail and low-detail maps
differ from retail's drawing by at most half a texel at the patch edges (0.25 m for colour, 0.5 m for
the 256 maps). The 5:6:5 detail maps, the smaller lightmaps and colour maps and the missing patches
need converting or filling before the copy.

**Layer masks and weights.** The patches' masks (from the load log) and their weight channels (layer
i in map i / 3, channels blue, green, red) agree: on Dalian Plant, FuShe Pass and Karkand, 422 masked
channels of which 5 are empty, and 4 unmasked channels with weight, which retail does not draw (Dalian
07x07 layer 0 over 17 % of the patch, FuShe 00x02 layer 3 over 7 %, 06x04 layer 5 over 1 %, Karkand
02x01 layer 1 at most 0.14). The import zeroes a channel outside the mask. Bit 6 is the water's
underwater layer, not a weight. Over every level, a texel weighs 1 layer in 35 to 99 %, at most 2 in
90.7 to 99.9 %, at most 3 in 99.76 % or more, and at most 4 to 6; the weights sum to 1 within 3 % at
p99 (Wake Island 2007: 2.0).

**The weights' format: a texture array.** Slices of up to 4 layers each, as many as the content has
layers, sampled with hardware filtering and mips. The retail import fills two BC1 slices of 3 layers
each, as vanilla stores them (block copy for the DXT1 maps, an encode for the 5:6:5 ones), with mips
built at load, since the detail maps ship one. The strongest-few form (indices and weights) would
cover vanilla with 3 layers at 99.76 %, but indices cannot be filtered, so it needs four point fetches
and a manual blend per pixel and a rule for its mips, and an RGBA8 texture of 2 layers alone costs
21 MB at 2048 with mips, against 5.3 MB for the BC1 array. It pays off only for many more layers than
vanilla has.

**Budget.** Whole-terrain textures with mips, at vanilla's density, for a 2048 m level (the largest):

| Texture                                  | Size   | Format         | MB   |
| ---------------------------------------- | ------ | -------------- | ---- |
| macro colour                             | 4096²  | BC1            | 10.7 |
| baked shadow and occlusion (lightmaps)   | 4096²  | BC1            | 10.7 |
| layer weights, 2 slices                  | 2048²  | BC1            | 5.3  |
| variation strength (low detail)          | 2048²  | BC1            | 2.7  |
| ring colour and strength                 | 1536², 768² | BC1       | 2.0  |
| heights, primary and ring                | 1025², 769² | R16       | 3.1  |
| normals, primary and ring                | 1025², 769² | 2 bytes   | 3.1  |
| total                                    |        |                | 37.6 |

The 1024 m levels need a quarter of it. The budget set for M4.3: **64 MB** per level, about 1 % of a
mid-range card's 6 to 8 GB, which leaves room for content at higher density. Uncompressed weights
(RGBA8, 43 MB) would not fit, which is one more reason for BC1 slices.

**Readers of the retail terrain outside its own drawing** (the whole Geom and RendDX9 code but the
object drawer is in the Vulkan build):

| Reader | What it reads | In M4.6 |
| ------ | ------------- | ------- |
| `BF2Render` frame constants, road shader, `BF2RenderWorld.inc`; undergrowth; roads | sun and GI colours (`getSunColorRaw`, `getGIColorRaw`), set by `terrain.sunColor` / `GIColor` in every `Sky.con` | kept: the adapter keeps the terrain object's lighting settings |
| `XpLightManager` | sets the GI colour; collects and draws terrain shadow geometry (`terrainCollectShadowGeometry`, `terrainDrawShadowMap`) | colours kept; the shadow geometry is M6's (cascades) |
| `BF2Render` environment save and load, `RendererConsole` water verbs, `Sky.con`'s `terrain.waterSunIntensity` | sun, GI, ambient, GI high and low, water colour, specular and normal map | kept; water is M5's |
| `StaticMeshDraw.inc` (both flavours) | water statics read the terrain's water constants and env map | kept until M5's water |
| `RoadCompiledRenderer` | the culler's view distance (`param18`) for road chunk visibility, the primary scale's y, sun and GI | the view distance must come from elsewhere when the culler goes (the engine's far plane, decision 9); roads are M5's |
| `UndergrowthSystemLoad` | patch count and size, primary scale, per patch no-detail flag, colour map, lightmap and height range | kept for the undergrowth's load until M5, which samples the world-space textures (decision 8) |
| `VideoOptions`, `BF2Render` (`lowQualityB`) | terrain quality | kept: the import's layer mask follows it |
| `BF2Render` flags (`m_flag35A`, slot 11, a no-op) | a render flag | kept |
| `BF2Render` streaming (`geometryStreamTick`) | touches the patches in the view and scan frusta | goes with the patches |
| camera height above the terrain (`applyFrameConstants`' CPU half, `TerrainWorldPass.inc`) | already the cluster's `getHeightInWorldCoords` | moves to the native terrain with the cluster |
| `OverGrowth` exports, `RoadEditable`, `TerrainEditable` | patch size and count through `ITerrainEditable` | editor only; not in the game |
| `TerrainConsole`, `TerrainCullerConsole` | `terrain.create` and `terrain.load` in every level; nothing sets culler values in vanilla | create and load kept; the culler's verbs go with it |

Everything else that asks about the ground (physics, AI, cameras, spawners, the menu map, projectiles)
reads the cluster, not the retail terrain.

**Answers.** M4.2 takes the ring from the cluster. Nothing lies under the primary; the import fills
the coarse region's centre by downsampling the primary. The triangle split is the (x + 1, z) to
(x, z + 1) diagonal everywhere. M4.6 keeps the terrain object's lighting and water settings and its
create and load, gives roads a view distance, keeps the undergrowth's patch queries until M5, and
drops the patches' streaming tick and the culler. The stitched textures' budget is 64 MB per level,
and the weights are a texture array of BC1 slices.

Not checked: the retail ring's drawn heights (the surrounding patches' own heights in
`terraindata.raw`) against the cluster's ring; the colour maps' origin (the editor's export), so their
half-texel placement is inferred from retail's drawing and the edge check; levels that do not load in
single player (Mashtuur City, Blue Pearl, Wake Island 2007) at run time, only through the census.
