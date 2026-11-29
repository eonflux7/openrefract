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
- The patches' maps on every vanilla level that loads in single player: colour, detail, low-detail
  and lightmap sizes per patch, their border texels, and the layer masks. That sets the stitched
  textures' sizes and how the import removes the borders (M4.3). From them, the stitched textures'
  memory on each level, and a budget for them that suits mid-range GPUs, set before M4.3.
- Every reader of the retail `Terrain`, its patches, its LOD tables or its culler outside the
  terrain's own drawing: the camera's height above the terrain, the engine's calls into the terrain
  object, overgrowth, decals, roads, water and anything else. Each one is either kept by the engine
  adapter in M4.6, moved to the cluster, or belongs to a later milestone.

## Done when

The notes answer each point with evidence, and say whether M4.2 takes the ring from the cluster
or from the files, what M4.6 must keep, and the stitched textures' budget.

## Notes
