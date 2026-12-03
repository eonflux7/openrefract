# M4.6 Retail terrain out

Status: see the [index](../m4-terrain.md). After M4.5.

## Scope

- Retail's patch and ring geometry, its LOD tables, its CPU culler, the terrain walk and
  `Shaders/terrain.slang`'s patch path leave the Vulkan build (`Code/RendVk/Terrain/`, the Vulkan
  halves listed in the README's Terrain section).
- The engine adapter keeps the calls the engine makes on the terrain object that M4.1 listed, with
  their answers now from the cluster or the native terrain (the camera's height above the terrain
  among them).
- The terrain object's sun, GI and water settings stay in the adapter only for the retail readers
  that remain (roads, undergrowth and water until M5); the native lighting already takes its sun from
  the light manager (`Scene/SceneLight.cpp`), not the terrain.
- The native terrain surface has a quality level with no layers: it shades from macro colour,
  variation and baked shadow and occlusion alone, and takes no weights. The engine's terrain quality
  (`m_lowQualityB`) maps onto it (decision 10) in place of emptying the import's layer masks, and at
  that level the import builds no weight array (retail skips the layer tables at load then, so there
  are no masks to clean the weights with). The notes confirm that retail reads the setting only at
  level load, so a change takes effect on the next load, as in retail.
- The retail import keeps only what loads the maps the stitching needs.
- The README's Terrain section and its code map describe the new terrain.
- The D3D9 flavour still builds with its own terrain.

## Done when

The Vulkan build links without the retail terrain's draw and cull code, the M3.13 maps draw as in
M4.5, and the D3D9 flavour builds.

## Notes

### 2026-11-30 — shape

Talked through with the owner before building: the Vulkan flavour **replaces the retail terrain's
translation units** (as M3.7 replaced the object drawer) rather than gating their bodies in place.
`Geom/Terrain.cpp`, `TerrainDraw.cpp`, `QuadPatch.cpp`, `SurroundingPatch.cpp`, the editable terrain
TUs, `RaQuadPatchAdapter.cpp`, `TerrainLightSampling.cpp` and `TerrainCullerConsole.cpp` leave the
Vulkan manifest (`BF2_REND_VK_REPLACED`); the engine adapter defines the `Terrain` class that
`Geom/Terrain.h` declares, natively, and a retail import reads `terraindata.raw` for what the maps
and layers need, seeking past the geometry, its LOD tables and the culler's tree. The retail files
stay untouched apart from the seams they already have. The alternative, more `#if` blocks inside the
shared retail TUs, was turned down: it keeps the D3D9 terrain body linked and spreads the Vulkan
flavour through retail code.

### 2026-11-30 — done

`Adapter/Terrain.cpp` (the terrain object), `Import/TerrainFile.{h,cpp}` (what the terrain needs of
`terraindata.raw`), the maps' import on the file's records (`TerrainMaps.cpp`), and `RendVk.cmake`
replacing `Geom/Terrain.cpp`, `TerrainDraw.cpp`, `QuadPatch.cpp`, `SurroundingPatch.cpp`,
`RaQuadPatchAdapter.cpp`, the four editable terrain units, `TerrainLightSampling.cpp` and
`TerrainCullerConsole.cpp`. `Code/RendVk/Terrain/` and `Shaders/terrain.slang` are gone. The retail
units are back to the branch base, without the M2.9 and M3.10 hooks and `.inc` splits; what other code
shares of them moved into `Geom/TerrainShared.inc`, `TerrainDrawShared.inc` and `TerrainAabb.inc`,
included in place by the retail units and by the adapter. `Geom/Terrain.h` keeps one hook
(`m_vkFile`). README: Terrain, the code map, the hooks, the timing items, decisions.

The link was the work list: with the units left out, the Vulkan link named the shared helpers
(the origin scratch used by particles, decals and roads, the raw reader used by roads, the box test,
renderer statistics and sky light used by overgrowth and undergrowth, `TerrainAabb::refresh` used by
the light manager) and the calls the kept code makes (the water and colour setters of the consoles,
`setLowQuality` and the culler's LOD distance from the video options, the streaming scan, the
culler's console registration, the two factories). The binary has no `TerrainCuller`, `QuadPatch`,
`SurroundingPatch`, `TerrainEditable` or retail draw symbol left. Roads guard a null culler as retail
does; the light manager's reads of the culler are in bodies 1.50 never calls.

**A correction to the scope.** Retail does read the terrain quality after load:
`VideoOptions`' terrain arms call `Terrain::setLowQuality`, whose `reloadForLowQuality` drops or
reloads the detail textures and the patches' detail layers and maps. In practice the change lands at
the next load, since `VideoSettings::applyToOptions` pushes nothing while a game is loaded. The
adapter's `setLowQuality` reloads the same way (`reloadTerrainQuality`), and the import stitches
again when the quality changes; at low quality there are no layers and no weights.

**Runs** (Linux, validation on, debug build, RTX 2060, `BF2_REND_VK_GROUND_CHECK=1`):

| Run                                 | Presents | Terrain file                          | Maps    | Ground check                                   |
| ----------------------------------- | -------- | ------------------------------------- | ------- | ---------------------------------------------- |
| Dalian Plant `flyover.txt`          | 9,282    | 8 by 8, 6 layers, 13 without, 3 slots | 31.2 MB | 0 mismatches, 0 off the ground, 0 cracks       |
| Dalian Plant `reload.txt`           | 5,994    | the same, twice                       | 31.2 MB | the same                                       |
| FuShe Pass `fushe-flyover.txt`      | 6,467    | 8 by 8, 6 layers, 0 without, 8 slots  | 31.2 MB | the same                                       |
| Karkand `karkand-flyover.txt`       | 6,343    | 4 by 4, 6 layers, 0 without, 8 slots  | 9.2 MB  | the same                                       |
| Karkand, terrain quality 1          | 6,345    | 4 by 4, none loaded (low quality)     | 7.9 MB, 0 weight slices | the same                       |

0 validation errors, no `[FRONTIER]` or "not part of the native terrain" line. The ring slots'
placements and the stitched maps' sizes and memory are M4.5's. Against the fly-over's baseline (the
retail terrain, saved in M4.5) 11 of 12 captures are within the threshold and edge-west differs as in
M4.5 (18.2); the reload's captures match its baseline (max 0.4). The low-quality sheet shows the
ground in macro colour and variation alone. The D3D9 flavour (`rend-d3d9-check`) builds and links.

Not checked: `setLowQuality` while a terrain exists (no script reaches it: the video settings apply
nothing in game); `terraindata.raw` before 0x1A and compact content (no vanilla level); the editor
image; the MSVC gates and Windows builds.
