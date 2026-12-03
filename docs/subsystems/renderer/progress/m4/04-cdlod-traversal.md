# M4.4 CDLOD traversal

Status: see the [index](../m4-terrain.md). After M4.2.

## Scope

The terrain's level of detail and culling on the GPU (decisions 2, 4 and 7).

- A quadtree over the terrain, its roots a uniform grid whose size the terrain chooses so that every
  region's edges fall on node boundaries (decision 4; the retail regions give the sector size), with
  each node's height range taken from the height regions at load
  (a min/max pyramid), and each node reading the finest region that covers it whole (decision 4).
- A compute pass per view walks it: frustum culling against the nodes' bounds, the level chosen by
  distance ranges with the morph regions between them, and the selected nodes written to a node list
  for that view with the indirect draw arguments.
- The level ranges are set from the regions' sample spacing, so that near the camera the nodes reach
  the finest region's full resolution, whatever the content gives. A node is not subdivided once
  its grid spacing reaches its own region's sample spacing, so a coarse region is not tessellated
  past its data.
- Several views: the pass takes a view and its own output, so M6's cascades run it again. M4 runs
  it for the main view.
- The pass leaves room for the scene's two-phase occlusion culling (M6).
- A debug view (a flag) colours the nodes by level.

## Done when

On the M3.13 maps the node lists are correct for the camera (checked with the debug view and a
readback count), validation-clean, with the pass's GPU time measured.

## Notes

### 2026-11-30 — design

Talked through with the owner before building (README decisions, 2026-11-30):

- **One thread per node**, one dispatch per view, rather than a top-down walk of one dispatch per
  level. Splitting is monotone (a child's box lies inside its parent's, and the ranges shrink with
  the level), so a node can decide alone, from its own box and its ancestors': it is drawn when it
  is in the view, every ancestor splits and it does not. No indirect dispatch is needed; the cost is
  in the total node count, about 0.1 ms at 350k nodes, and the node table would serve a top-down walk
  unchanged.
- **Quarters** (Strugar's CDLOD): a child that stays outside its own level's range is drawn by its
  parent at the parent's level with a half grid, so the list has two kinds and two indirect draws,
  rather than every child drawn at its own level fully morphed.

Chosen without a fork, as proposed: the roots are the largest power-of-two multiple of the leaf
that tiles the regions' bounding rectangle; a node splits while its spacing is coarser than the
finest region overlapping it (not its own region, which would stop a node straddling a region edge
short of the finer region); the height ranges are built on the CPU from samples the heightfield now
keeps; the ranges come from the finest spacing and the view's projection, at least 4 node sides;
the code is native, in `Code/RendVk/Ground/`.

### 2026-11-30 — done

`Ground/{Ground.h,Ground.cpp,Blocks.h}`, `Shaders/ground.slang` (no entry points) and
`groundpasses.slang` (README, Ground). The heightfield keeps a CPU copy of each region's samples
and a generation count, which the ground watches, so the import is untouched. `scene::viewPlanes`
and `scene::pixelScale` moved out of the GPU scene for both to use. The debug views are drawn
through `scene::drawDebugViews`, so `BF2Render.cpp` no longer includes the heightfield's header.

The trees (logged at each load):

| Level        | Roots                | Levels | Nodes | Built  |
| ------------ | -------------------- | ------ | ----- | ------ |
| Dalian Plant | 3x3 of 2048 m        | 6      | 2045  | 7.1 ms |
| FuShe Pass   | 3x3 of 2048 m        | 6      | 2045  | 7.0 ms |
| Karkand      | 3x3 of 1024 m        | 5      | 1021  | 5.7 ms |

Every node has a region and no region is misaligned; the primary stops at 2 m (level 5, level 4 on
Karkand) and the ring at 8 m (4 m) as M4.1 predicted. Nothing is dropped (the capacity is the node
count).

**Runs** (Linux, validation on, debug build), with `BF2_REND_VK_GROUND_CHECK=1`,
`BF2_REND_VK_GROUND_DEBUG=1` and timing: Dalian Plant `reload.txt` (0 validation errors over 6,004
presents; the tree rebuilt on the second load and its first selection identical), `fushe-flyover.txt`
(0 over 6,480) and `karkand-flyover.txt` (0 over 6,355). The check compared every in-game frame's
list with the CPU's selection: 1,795 frames and 117,450 items on Dalian Plant, 4,236 and 177,366 on
FuShe Pass, 4,114 and 54,352 on Karkand, with no item differing and none near a threshold.

Per frame: 40 to 60 full nodes and up to 16 quarters on the 2048 m levels (86k to 127k triangles
once the grids draw), 12 to 17 full nodes and no quarters on Karkand (its levels' ranges, 300 m at
the finest, reach over most of its 1024 m sectors, so every split node's children are in range). The pass takes 0.01 to 0.02 ms of GPU time (p99 0.02, max 0.04) and its CPU
side 0.05 to 0.09 ms (the readback, the constants and the check's copy); the tree's build, once per
load, is the 7 ms maximum.

The debug view's outlines lie on the ground and get finer towards the camera, the same on both loads.
Its colours were first written at 1.0, which the tonemap turns near white; they are now low scene
values so the levels' hues show. With them, Dalian Plant `flyover.txt` with the check and the debug
view: 0 validation errors over 9,296 presents, 6,000 frames and 286,301 items checked, none
differing. The D3D9 flavour builds.

Not checked: views other than the main one (M6); a region set whose edges are not on leaf boundaries
or that leaves holes (the code logs them; no vanilla level has one); the MSVC gates and Windows
builds. Nothing draws from the lists yet but the debug view (M4.5).

