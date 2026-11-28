# M3.5 Retail import: static meshes

Status: see the [index](../m3-native-base.md).

## Scope

The retail layer's import for static meshes, the only code that knows their technique names.

- **Material translation.** At template load each retail material becomes a native material
  instance:
  - base → base colour, sRGB decoded to linear;
  - detail and its normal map → the detail map, which covers 65% of the materials completely
    (M3.2);
  - alpha test → cutout;
  - parallax detail → plain detail;
  - roughness and metalness from the surface-class table (decision 11), with no search for a gloss
    source in static content.
- **Dirt and crack**, in 21% of the materials, read tiling texture coordinate sets of their own and
  cannot be baked at load (M3.2). They go to a retail surface module that the import layer owns: it
  composites base, detail, dirt and crack per pixel from their sets and hands the standard
  surface's inputs to the native lighting.
- **Lightmaps.** The baked lightmap's channels become the instance's occlusion and shadow inputs,
  through its atlas offset. No material reads the lightmap itself, so M6 can replace the baked
  lighting (README, decisions).
- **Textures without an sRGB form** are converted when they load, since the material system reads
  colour textures through sRGB views and refuses others (M3.3): the 16-bit formats, which hold 336
  A4R4G4B4 and 8 R5G6B5 object colour maps and 1,268 R5G6B5 detail maps, are expanded to 8 bits per
  channel. All 16-bit textures together are 219 MB in the archives; a level loads a part of them.
- **Strips become lists** at import: material pipelines draw triangle lists (M3.3).
- The levels' `Envmaps/EnvMap0.dds` is not loaded (decision 8).
- **Removed from the build:** the retail-shaped parts of the M2 queue (`queue::Material`'s feature
  bits, `queue::Lighting` and the retail formulas in `mesh.slang`), and the leaf and trunk arms. No
  vanilla static object reaches those arms, since every tree is overgrowth (M3.2, M5).

## Done when

The translation is tuned by eye on several maps; retail's look is not matched.

## Notes
