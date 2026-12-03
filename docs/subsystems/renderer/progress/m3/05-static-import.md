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

### 2026-11-29 — done

The import is in (README, Queue and materials, Retail import): `Code/RendVk/Import/` (parts, the
translation, the surface-class table, refresh, the retail static layers' block),
`Shaders/meshscene.slang` (the queue's records, vertex pulling, baked inputs and lighting for every
model's scene entry), `standardscene.slang`, `staticlayers.slang` and `staticlayersscene.slang`. The
queue was rewritten to draw native material instances; `mesh.slang`, `queue::Material`,
`queue::Lighting`, the leaf and trunk arms and M2's static-mesh light colours in the frame constants
are gone.

Choices made here, each within the scope:
- **The model follows what a material names**, not what has loaded: the flag, the slot's texture
  and the coordinate set. Textures get their images after the template has loaded (the first run
  imported every material before any of its textures had an image, so all 770 on Dalian Plant were
  standard surfaces and drew only because an unrelated reload refreshed them), so every image a
  texture gets counts (`texture::images`) and the imported instances rebuild before the next draw.
- **Dirt and crack are one retail model**, not two: no vanilla material needs another split, and
  the model composites as retail's shader does, in linear space. Crack is drawn on every material
  that has it; retail drops it without a normal map (`_CRACK_ 0` on the vertex-lit path).
- **The native tangent carries its handedness** (`short4n`, w the sign), converted at load from the
  file's flip byte, which retail's shader reads as the position's w. Every vanilla static mesh has
  one tangent set and no binormal (all 1,105 files), so the second set is dropped.
- **Baked inputs are general**: a texture with a channel each for occlusion, shadow and baked
  light, and a colour for the light. The lightmap fills them (blue, green, red); the light is the
  single-point colour times `scene::retailLux`. `LightInputs` gained the irradiance term for it.
- **Strips:** none in vanilla (all 1,105 static meshes are lists); the rewrite is there for other
  content and has not run.
- **Not matched, on purpose:** alpha-tested materials with detail cut out by the base's alpha only
  (retail multiplies the detail's in); the quality masks no longer pick layers or the lightmap.
- The surface-class table is coarse: vanilla's base and detail textures are mostly shared atlases
  (`common_02_de.dds` covers 258 materials), so paths cannot tell metal from concrete. Metalness is
  0 throughout.
- `tools/rendvk/karkand-views.txt` holds five views of Strike at Karkand's town, a second map with
  many dirt and crack layers (1,025 standard and 221 retail-layers instances). Levels are not
  centred on the origin, so such views take their positions from the level's statics.

Checked: `tools/rendvk/reload.txt` on Dalian Plant loads, reloads and quits through the menu with
0 validation errors and 0 warnings; the fly-over on Dalian Plant (634 standard and 136
retail-layers instances); `karkand-views.txt` on Strike at Karkand. The translation was looked at on
these two maps, not tuned further: the surface classes and the light scales stay as first set.
Not looked at: blended (alpha mode 2) materials, the strip rewrite, a lock of an expanded 16-bit
texture, and the tangent sign on uncompressed meshes.
