# M4.2 Height import

Status: see the [index](../m4-terrain.md). After M4.1.

## Scope

The terrain's heights and normals as native resources (decisions 1, 4, 6 and 8).

- The native terrain takes a list of height regions (decision 4), each a height texture with a world
  mapping (rectangle, sample spacing, height scale and offset), a priority and its grid squares'
  triangle split (M4.1 gives the cluster's). Any number works,
  one included. It knows nothing of the cluster or of retail's files.
- The retail layer gives two regions when the level loads: the primary from
  `world::IHeightmapCluster` (decision 1), and the ring merged into one coarse region over the whole
  terrain, from the cluster or from its files if M4.1 finds the cluster does not hold it. It takes
  the heights as the cluster stores them, at their full resolution, and frees nothing the engine owns.
  The coarse region is one rectangle, so its texture needs heights under the primary too; the import
  fills them by downsampling the primary (M4.1), which keeps the coarse region a valid ground for its
  min/max pyramid and any sampler that reads it.
- Before the ring is taken from the cluster, the retail ring's drawn heights (the surrounding
  patches' heights in `terraindata.raw`) are compared with the cluster's ring, at the inner edge
  in particular, where the edge rule leaves steps of up to 147 m in the ring's first cell (M4.1). If
  retail draws no such step, the notes record whether the step is accepted (it is the ground physics
  uses) or the import smooths the ring's inner cells.
- A compute pass makes a normal texture from each height texture at load, matching the cluster's
  interpolation where the near field must agree with physics. It takes a rectangle, so it can be run
  again over a changed area later (an editor, deformation) at no cost now.
- Both are bindless, made and destroyed with the level, and their mapping is documented in the README
  for M5's samplers.
- Nothing draws from them yet. A debug view (a flag) shows them so the import can be checked.

## Done when

On the M3.13 maps the textures load and unload with the level (a reload leaves none behind),
validation-clean, and a check of sample points against `getHeightInWorldCoords` agrees within the
height texture's precision.

## Notes
