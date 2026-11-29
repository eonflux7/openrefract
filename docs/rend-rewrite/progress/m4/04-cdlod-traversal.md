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
