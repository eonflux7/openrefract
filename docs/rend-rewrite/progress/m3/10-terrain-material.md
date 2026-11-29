# M3.10 Terrain material

Status: see the [index](../m3-native-base.md).

## Scope

The native terrain shading model (decision 3).

- A general layered model: each layer a standard surface (base colour, normal, roughness) blended by
  weight maps, with a far colour and occlusion and shadow inputs.
- It takes only a world position, a normal and the terrain texture coordinates, so M4 uses it
  unchanged, and new content can give layers full PBR data.
- The import layer maps retail's terrain onto it: the colour map, the detail layers and their
  weights, the low-detail texture and the lightmap.
- Drawn on the retail patch geometry and CPU culler exactly as M2.9 left them. They stay in the
  retail layer until M4 replaces them; the terrain does not join the GPU scene.
- The hemi map is imported where the meshes that read it need it (M3.11).
- Compact terrain is not ported unless vanilla content uses it (decision 12): the load logs the
  compact flag, and if no vanilla level sets it, that arm logs and stops.

## Done when

The terrain draws with the native material on the M3.13 maps, and the load logs the compact flag.

## Notes

### 2026-11-29 — done

The terrain surface is in (README, Material system and Terrain): `Material/TerrainSurface.{h,cpp}`
and `Shaders/terrainsurface.slang`, with a start-up check of its own (`Material/TerrainCheck.cpp`).
The retail import that fills it is `Import/Terrain.{h,cpp}`; `Shaders/terrain.slang` keeps retail's
patch and ring geometry and evaluates the surface in its fragment stages, lit by the native light.
The terrain's sun and GI colours and the frame constants' display scale (`retail`) are gone; the
clear colour keeps its own scale.

Choices made here, each within the scope:
- **Tiles.** The surface takes a world position, a normal and the coordinates of the tile it lies
  in; a tile's maps (macro colour, two weight maps, a strength map) come with each draw and cover
  the tile with their edge texels on its edges. A patch and a ring patch are each a tile. The block
  holds what the terrain shares (layers, variation terms, fade). M4's geometry can split its nodes
  along tiles, or look the tile up per pixel, without changing the model.
- **Layers modulate a macro colour.** Base colour is the macro colour times the weighted layers;
  the weights' remainder is neutral (colour 1). Retail's detail textures are grey-centred and
  multiply the colour map, so they come in with a colour factor of 2^2.2; content with absolute
  layer colours leaves the macro colour absent. Retail sums the layers without a remainder; the
  difference shows only where the weights sum below 1.
- **The fade is by view distance**, between two distances in the block, where retail fades by the
  geomorph factor (a squared distance with the camera's height above the terrain). The import takes
  the culler's LOD 0 morph distances, after the culler's first update, and follows them when its LOD
  distance changes (zoom).
- **Variation terms** are what retail's low-detail term becomes: a tiling texture's channel, top or
  triplanar, as max(mix(1, 2v, s), 0)^contrast, its strength from the tile's strength map. Retail's
  two factors are two terms with contrast 2.2, since retail multiplies them in gamma space. Its
  half-strength top term near the camera is the term's `nearStrength`, applied on every tile (retail
  only on patches with detail layers).
- **Normal maps per layer**, in each plane's frame built from the world axes, with side normal maps
  for triplanar layers. No vanilla level ships one (only `Detail_Mud01_normal.dds` exists, and no
  level names its base), so only the check exercises them.
- **Roughness** comes from a class table on the detail texture names (decision 11); the eight
  environment-mapped layers in vanilla (on seven maps, mostly mud, oil and puddle textures) are
  classed wet, 0.35. Metalness 0.
- **Baked inputs.** The patch's lightmap is the drawing pass's, as for meshes: green the shadow
  input, blue occlusion. Its red channel is not read (retail's terrain shader does not read it).
  The ring has none.
- **The pipelines stay the terrain's own** (retail's winding), so the model registers no pass
  entries; the check registers one for its own pass.
- **Compact terrain**: a census of every vanilla `terraindata.raw` (22 levels, from `client.zip`)
  found version 26 and the compact flag 0 in all of them, all with 6 detail textures. The load logs
  the flag; a compact terrain logs that it is not ported, makes no base grid and loads no patch
  vertices, so nothing draws. The base grid and the shader's compact arm are removed.

Checked: the start-up check passes (`4 terrain-surface cases evaluate on the GPU as expected`). The
Dalian Plant fly-over (`tools/rendvk/flyover.txt`) draws every view, the surrounding ring lit by the
same sun as the patches. `tools/rendvk/reload.txt` on Dalian Plant loads, reloads and quits through
the menu: 0 validation errors, 0 warnings over 6,002 presents; both unloads leave 0 scene
instances; the reload makes the terrain's instances again. Strike at Karkand
(`tools/rendvk/karkand-views.txt`) and FuShe Pass (the same views moved to its middle) draw with the
native surface and no validation messages; on FuShe the triplanar variation term shows on the steep
slopes. The layers fade from 30 to 68 m once the culler has run, 35 to 79 m after its LOD distance
changes at spawn. Every terrain logs `compact 0`. The D3D9 flavour still builds. Not checked: frame
times (M3.13), a device re-creation, a level with layer normal maps (none in vanilla), and the MSVC
gates (not available on this machine; the only change outside `Code/RendVk` is
`Geom/Terrain.cpp`, under `BF2_REND_VK`). Seen, not changed: with the water undrawn (M5), the sea
floor around Dalian Plant now shows lit, with its tiling visible from above.
