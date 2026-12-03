# M4.5 CDLOD draw

Status: see the [index](../m4-terrain.md). After M4.3 and M4.4.

## Scope

The terrain drawn from the node lists.

- One shared grid mesh, drawn by one indirect draw per view; the vertex shader places each vertex
  from its node, reads the height and normal textures and morphs between levels. The grid splits
  each square as the node's region states (decision 4), so where nodes reach the region's spacing
  unmorphed, the drawn ground is the region's source ground (for the retail import, physics).
- Regions at mixed resolution (decision 4): each node reads its region, and where regions meet, the
  edge takes the coarser side's spacing and the finer side's heights, so there are no cracks.
- The terrain surface evaluated with world-space inputs (M4.3).
- The layer fade takes the surface's own distances, set by content or the quality settings
  (decision 10), where M3.10 took retail's culler's LOD 0 morph distances; the import's tracking of
  the culler goes.
- The depth the first-person and scene passes expect, in the same pass order as the M3 terrain.

## Done when

The M3.13 maps draw their terrain this way, validation-clean, with no cracks (where regions meet included), and at eye height the
ground agrees with the cluster's heights inside the finest level's unmorphed range.

## Notes

### 2026-11-30 — design

Talked through with the owner before building; the owner took every recommendation:

- **A surface per height region.** The ground keeps a table of terrain surface instances, one per
  region (`ground::setSurface`); each pixel shades its item's region's. The import gives the primary
  the patches' instance and the ring the ring's, whose variation terms tile by their own constants.
  The heightfield stays the ground's shape alone, for M5's readers.
- **Four index ranges, four indirect draws.** One index buffer holds the full grid and the
  quarters' half grid, each split along either diagonal; there is no vertex buffer (the index is
  the column and row). The node list has four kinds (full or quarter, times the node's region's
  split), one multi-draw with each kind's first instance at its items. The morph follows the split:
  an odd-odd vertex lies on the coarser square's diagonal and moves along it, to (-1, +1) with the
  anti-diagonal split, so a fully morphed grid is the coarser grid with the same split (Strugar's
  (-1, -1) is the main diagonal's).
- **The edge rule per vertex.** Every height is the covering region of highest priority, so a
  coarse edge vertex takes the finer side's height. A node's edge vertex looks just across its edge;
  where the region there is coarser than the node's grid, the vertex is put on that region's edge as
  its own nodes draw it (its odd vertices morphed by their own distances). No table is built; any
  number of regions works.
- **The fade's own distances.** The import stops tracking the culler; the surface's defaults are
  35 to 80 m (M3.10's look), `BF2_REND_VK_TERRAIN_FADE=start,end` replaces them for tuning, and the
  ground gives the distance over the view's zoom (a new `scene::View::zoom`, the adapter's
  `IRenderView::getZoom`), so a scope keeps the layers on what it magnifies. A native quality
  module waits until it has more than this to hold.
- **Normal mips.** The heightfield's normal textures get their full mip chain, the unit normals
  averaged over each texel's footprint and renormalised, so the far ground's shading does not
  shimmer.
- **Comparison and checks.** `BF2_REND_VK_RETAIL_TERRAIN=1` draws the retail patches and ring
  instead until M4.6. `BF2_REND_VK_GROUND_CHECK` also reads back every drawn vertex (a compute pass
  running the vertex shader's placement), and compares on the CPU the unmorphed vertices and the
  triangles of unmorphed squares at their region's spacing with the ground (the heights and the
  split), and each item's edge vertices with the item across (cracks).

### 2026-11-30 — done

`Shaders/grounddraw.slang` (the draw and the check), `ground.slang` (the vertex placement, shared),
`Ground/Ground.{h,cpp}` (the grids, the draw, the surfaces, the draw check), the node list's four
kinds (`Ground/Blocks.h`), the heightfield's normal mips (`csNormalsMip`, `regionNormalGrad`),
`scene::View::zoom`, the surface's default fade and its override, and the world pass drawing the
ground (`terrainDrawGround`; the retail patches and ring with `BF2_REND_VK_RETAIL_TERRAIN=1`)
(README, Ground, Heightfield and Terrain).

**Runs** (Linux, validation on, debug build, RTX 2060), all with `BF2_REND_VK_GROUND_CHECK=1`:

| Run                                | Presents | Frames | Unmorphed vertices | Triangles  | Edge vertices (regions meet) | Edge rule |
| ---------------------------------- | -------- | ------ | ------------------ | ---------- | ---------------------------- | --------- |
| Dalian Plant `flyover.txt`         | 9,300    | 7,048  | 156.9 M            | 156.2 M    | 35.9 M (720k)                | 510k      |
| Dalian Plant `reload.txt`          | 6,014    | 1,794  | 43.2 M             | 39.4 M     | 11.8 M (67k)                 | 0         |
| FuShe Pass `fushe-flyover.txt`     | 6,490    | 4,236  | 73.9 M             | 72.4 M     | 17.5 M (0)                   | 0         |
| Karkand `karkand-flyover.txt`      | 6,360    | 4,114  | 52.6 M             | 98.5 M     | 4.6 M (50)                   | 396       |

0 validation errors; every frame's node list matched the CPU's selection; no unmorphed vertex off
the ground (worst 0.0000 m), no triangle off it (worst 0.8 mm, the float error of a plane's centre),
no crack (worst 0.2 mm). So at their region's spacing, unmorphed, the drawn heights are the samples
and the drawn triangles split as the region does: the ground physics uses, with M4.2's check tying
the samples to the cluster. The reload's second tree was built and drawn like the first.

The sheets look as M3.13's (`progress/m3/close/`), FuShe Pass's overview cut at the far plane
included (decision 9). Against the retail terrain in the same build (`BF2_REND_VK_RETAIL_TERRAIN=1`,
saved as the fly-over's baseline), 11 of 12 captures are within the compare's threshold; edge-west
differs (18.2): retail's ring draws nothing west of the plant there (as in M4.4's runs), while the
ground draws the cluster's ring heights, the ground physics has.

**Cost** (Dalian Plant fly-over, `--timing`, the same build): the scene pass's GPU time p50 0.82 ms
with the retail terrain and 1.10 ms with the ground (p95 1.64 and 2.12, max 3.08 and 3.41); the
ground draws the whole ring where retail culls some of it. The CPU side: the retail draw lists' 0.10
ms p50 (`cpu:terrain walk`) against the ground draw's 0.03 ms. The draw check's readback is only
built with the check.

Found on the way: the first draw check reported cracks at node corners; a dump of a frame showed
the vertices crack-free and the check reading the wrong item (a point just across a corner can lie
on the boundary of a larger item whose facing side is on another line). The check now requires the
item across to have its side on the vertex's line. `tools/rendvk/run.py`'s compare sheet crashed the
first time a capture went over the threshold (`list.append` with three arguments); fixed.

Not checked: views other than the main one (M6); zoom above 1 (no script zooms; the first selection
logs zoom 1); the low terrain quality (M4.6); a region set with three or more regions, or a region
whose spacing is not a level's (the tree's build logs it; its edges with finer regions are not joined); Midnight Sun's ring
step; the MSVC gates and Windows builds. The D3D9 flavour builds.
