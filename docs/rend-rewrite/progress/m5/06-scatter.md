# M5.6 Scatter

Status: see the [index](../m5-world.md). After M5.2 and M5.4.

## Scope

A native scatter system for ground cover, and the vanilla undergrowth through it (decision 3).

- **Layers.** A scatter layer is a density texture in world space (its own origin and spacing, as
  the terrain's textures, M4 decision 3) and a list of types: a mesh, a density, a scale range, how
  far it aligns to the ground normal, a ground tint (how much of the terrain's macro colour it takes)
  and its range. Any number of layers.
- **Generation.** Each frame a compute pass walks the cells within range of the view, places
  candidates in each cell by a deterministic hash of the cell (stable as the camera moves), keeps
  those the density allows, puts them on the heightfield with its normal (M4 decision 8), thins and
  fades them with distance and writes them into its range of the scene's transient instance stream
  (M5.2), which culls them for each view, chooses their levels and draws them with the rest. Nothing
  is kept between frames; a cache is added only if measurements ask for one. The generation keeps
  to cells within range of the camera; the shadow views (M6) cull the same instances.
- **Drawing** with the foliage surface and its wind (and so the air hook), the baked shadow and occlusion from the
  terrain's world-space inputs.
- **The import.** `Undergrowth.cfg`, `.raw` and `.dat` become layers, types and pool meshes, with
  densities that give about retail's amount of grass. The import converts retail's lattice into a
  plain density in instances per m² (M5.1: floor(√d × 17.07)² / 17.07² for a type's density d) and
  the material-id map into one density layer per material; the scatter knows no lattice. The undergrowth's per-patch reads of
  `terraindata.raw` through the terrain adapter go (M4.6).
- The view's range and density scale are native quality settings.

## Done when

On the M4.7 maps that ship undergrowth it draws stable under a moving camera, faded at its range,
validation-clean, with its GPU time and instance counts recorded, and a reload leaving none of its
resources behind.
