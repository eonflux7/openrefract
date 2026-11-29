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
