# M4.3 World-space layers

Status: see the [index](../m4-terrain.md). After M4.1.

## Scope

The terrain surface's inputs become world-space (decisions 3 and 5).

- The terrain surface (`Material/TerrainSurface.{h,cpp}`, `Shaders/terrainsurface.slang`) takes
  whole-terrain textures sampled by world position in place of a tile's maps with each draw: macro
  colour, layer weights, variation strength and baked shadow and occlusion. Its shading (layers,
  variation terms, fade, roughness) does not change, except that each layer fades to far values of
  its own (decision 11): a far colour and roughness, by default the layer's mean colour and its
  roughness. The retail import sets far colour 1 and the terrain's far roughness.
- The weights hold any number of layers: a texture array in the content's format, with a table
  naming each layer's slice and channel, normalised so they sum to 1 (M4.1 rules out indices and
  weights). Vanilla's six are what the import fills, in two BC1 slices of three, normalised by the
  import. Each world-space texture carries its own origin and texel spacing, so the stitched
  lightmaps sit exactly where the generator put them. Macro colour and variation strength are
  optional, and content without them takes no special case (decision 3).
- The retail import (`Import/Terrain.{h,cpp}`) stitches each patch's maps into those textures,
  copying their blocks (the maps carry no duplicated border, M4.1), turning the per-patch layer masks into weights and building mips across
  patch edges, within M4.1's budget. The ring's maps go in the coarse textures over the ring.
- The check (`Material/TerrainCheck.cpp`) covers the world-space inputs, and a terrain with no macro
  colour fading to its layers' far colours.
- Still drawn on the retail patch geometry, so the change of inputs is checked apart from the change
  of geometry, as long as the patch shader's change stays small: that path leaves in M4.6. If it
  does not, the inputs are checked with debug views (as M4.2's) and first drawn in M4.5.

## Done when

The M3.13 fly-overs look as in M3.13's screenshots apart from the patch seams the stitching removes,
validation-clean, and the per-tile inputs are gone from the surface.

## Notes
