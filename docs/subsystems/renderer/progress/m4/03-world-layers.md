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

### 2026-11-30 — design

The owner chose, before the work, between two ways into the whole-terrain textures and two mip
chains (the first follows from facts M4.1 did not have):

- **One GPU compose pass, not block copies.** The ring patches are drawn rotated or mirrored by their
  placement (`SurroundingPatch::setupPlacement`: most slots swap or negate the axes), so their maps
  cannot be copied block for block into a world-aligned texture; the weights must be decoded anyway
  (masked, normalised, some 5:6:5 with one mip); and the maps' sizes vary (128 and 256 lightmaps,
  Midnight Sun's 256 colour maps, under-sea patches without maps, the texture quality's dropped
  mips). So every map goes through texture composition (`Texture/Compose.h`, native): sampled,
  encoded to BC1 on the GPU and copied in. M4.1's "block copy, no re-encode" gives way: BC1 sources
  are re-encoded, which keeps a block's endpoints where its colours reach them, not bit-exact.
- **The mips stop where a patch is one 4x4 block** (8 of 13 levels on a 4096 texture, down to 64 m
  texels), so no level mixes two patches.

Smaller choices made with them: the baked shadow and occlusion are a map of the surface, which
returns a shadow input beside its `SurfaceInputs`; each patch's layer mask is applied when stitching,
while low terrain quality and the debug-hidden layer stay switches on the instance; a layer's
default far colour is read by the shader from its colour texture's last mip (no readback, right after
a reload); the maps are stitched again only when one of their sources gets a new image.

### 2026-11-30 — done

The surface's maps are world-space (README, Terrain, Textures and Material system):

- **Texture composition** (`Texture/Compose.{h,cpp}`, `Shaders/compose.slang`), native: a BC1 texture
  (or a 2D array of weights) from a grid of cells, each with its own sources and orientation. The
  graphics layer gained `CommandList::copyToTexture` (a GPU buffer into a mip) and
  `TextureDesc::array` (a one-slice texture sampled as an array). A start-up check composes known
  cells and reads them back.
- **The terrain surface** takes four optional maps, each with its own origin and texel spacing
  (`terrain::Map`): macro colour, weights (a 2D array; each layer names its slice and channel),
  strengths and a baked map whose channels are the shadow and occlusion inputs; `evaluateTerrain`
  returns the shadow beside the `SurfaceInputs`. Each layer fades to far values of its own (decision
  11). Weights summing over 1 after compression are scaled back to 1. `TerrainTile`, the per-draw
  maps and the patch records' lightmap are gone; the patch shader's change is small, so the inputs
  are checked on the retail patch geometry as planned.
- **The retail import** (`Import/TerrainMaps.{h,cpp}`) stitches the patches' and the ring's maps;
  `Import/Terrain.cpp` fills the instances from them. The layer mask is applied per patch when
  stitching; low terrain quality (no layers) and the hidden layer stay on the instance.

Found on the way:

- **Most maps get new images after the load.** On Dalian Plant 238 of the 326 source textures got
  new images in place between `terrainLoaded` and the first frame, so stitching at load did the work
  twice (the first stitch was queued and dropped unrun). The maps and instances are now made when the
  terrain first draws; every run since stitched once per load.
- **The ring's orientation.** Each slot's orientation comes from its placement (Dalian Plant: slot 1
  as is, 3 swapped and mirrored in u, 5 mirrored in both). A scratch check decoded the ring maps of
  four levels, placed each slot under all eight orientations and scored how its edges continue its
  neighbours. The corners, scored against the placed sides, chose the derived orientation on all four
  levels with clear margins (5 to 17 against 13 to 52 for the next best), which a wrong side would
  break. The sides alone, scored against the patches' edge, are ambiguous (margins under 10 % and
  some disagreements): the ring's colour does not continue the primary's there, as M4.2 found for
  the heights.
- **Memory.** Dalian Plant and FuShe Pass: 31.2 MB of maps (colour and baked light 4096, weights
  2048 in 2 slices, strengths 2048, ring colour 1536, ring strengths 768); Karkand 9.2 MB. With
  M4.2's heights and normals (9.4 MB on a 2048 m level) that is 40.6 MB, inside M4.1's 64 MB.

**Runs** (Linux, validation on, debug build, RTX 2060). On the final build, each start logging the
compose check and the 4 terrain-surface cases passing, and each load stitching once: Dalian Plant
`reload.txt` with the heights check, 0 validation errors over 6,002 presents, the heights released
at the disconnect and at the quit, the heights check as M4.2's; Strike at Karkand
`karkand-flyover.txt` with the heights check, 0 over 6,354. Before the compose check and the deferred
stitch, the same shaders and maps: Dalian Plant `flyover.txt`, 0 over 9,302; FuShe Pass
`fushe-flyover.txt` (already stitching once), 0 over 6,480. Each fly-over's captures look as
M3.13's sheets (`progress/m3/close/`), the ring edges included; the patch seams the stitching
removes are too faint to see at the captures' distances. The D3D9 flavour builds.

Not checked: Midnight Sun's 256 colour maps and the 128 lightmaps of Dragon Valley and FuShe Pass at
run time beyond the fly-overs (the compose check covers resampling only in its box mips); the
levels that do not load in single player; the texture-quality setting's dropped mips; the MSVC gates
and Windows builds.
