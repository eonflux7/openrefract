# M4.5 CDLOD draw

Status: see the [index](../m4-terrain.md). After M4.3 and M4.4.

## Scope

The terrain drawn from the node lists.

- One shared grid mesh, drawn by one indirect draw per view; the vertex shader places each vertex
  from its node, reads the height and normal textures and morphs between levels. The grid splits
  each square as the node's region states (decision 4), so where nodes reach the region's spacing
  unmorphed, the drawn ground is the region's source ground (for the retail import, physics).
- Regions at mixed resolution (decision 4): each node reads its region, and where regions meet, the
  finer side's edge vertices take the coarser side's spacing and heights, so there are no cracks.
- The terrain surface evaluated with world-space inputs (M4.3).
- The layer fade takes the surface's own distances, set by content or the quality settings
  (decision 10), where M3.10 took retail's culler's LOD 0 morph distances; the import's tracking of
  the culler goes.
- The depth the first-person and scene passes expect, in the same pass order as the M3 terrain.

## Done when

The M3.13 maps draw their terrain this way, validation-clean, with no cracks (where regions meet included), and at eye height the
ground agrees with the cluster's heights inside the finest level's unmorphed range.

## Notes
