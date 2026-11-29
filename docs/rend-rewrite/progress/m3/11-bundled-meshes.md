# M3.11 Bundled meshes

Status: see the [index](../m3-native-base.md).

## Scope

- **Geometry.** The import layer puts the template's geometry into the pool in a packed layout of
  the renderer's own, not through retail's buffer build. Vanilla uses one vertex declaration for 500
  of its 506 bundled files (M3.2).
- **Materials:**
  - colour → base colour;
  - roughness and metalness from the surface-class table, with the gloss in the colour map's alpha
    (the `colormapgloss` techniques) varying roughness within the class's range (decision 11);
  - the normal map;
  - the GI map (133 materials; retail multiplies diffuse and specular by it) → occlusion. Whether
    the maps are coloured is checked here;
  - the alpha modes → cutout and blended;
  - animated UVs (6 materials) → a per-instance UV transform;
  - the SpecularLUT is dropped, and the env-mapped techniques need no translation (M3.4's specular
    ambient).
- **Instances** come through the adapter with a transform per part (M3.7). The bundled mesh's own
  touch, called by the adapter's deferred pass in place of the D3D9 draw half, makes the
  translations M3.7's scope lists: geom and LOD to variant, first person (the FOV override, and the
  local player's vehicle in first-person view without the top-down camera), the flags, the excluded
  part as a hidden part, and part 0's matrix in every part when part 1 holds the zero-matrix marker
  (M3.7 notes).
- **Passes.** The depth-only queue (`RSMTZOnly`), transparency and the first-person draws go with
  them. First person uses the renderer's second view (`+0xD4`) and draws after the world. Before the
  depth-only queue is mapped, find what content reaches it; if it masks surfaces (water inside
  hulls, for example) it becomes a native depth-mask material.
- **Ambient from the hemi map.** The terrain's hemi map becomes a general ambient input for these
  meshes: sky visibility and ground colour over the terrain, read at the instance's position, so a
  vehicle under a building or in a valley is not lit by the open sky before M6 has shadows and
  ambient occlusion. M6 decides whether its lighting replaces it.
- Meshes drawn as particles (`MeshParticleMesh`, most of `effects/`) are M5.

## Done when

Vehicles and props draw on several maps.

## Notes

### 2026-11-29 — vehicles and props draw

Bundled meshes draw from the GPU scene (README, Bundled meshes, GPU scene, Material system):
`Import/BundledMesh.{h,cpp}`, `Mesh/BundledMeshBuffers.inc`, `Mesh/BundledMeshDraw.inc` and
`Mesh/BundledMeshScene.cpp`; the D3D9 buffer build and material finalization moved unchanged into
`Geom/BundledMeshBuffers.inc`. The scene gained joints, texture transforms, world bounds, overlay
layers and instance visibility; the standard surface three options.

What the content holds, from a census of the 506 bundled files (`mesh_materials.py`'s reader):
- **Layouts.** 500 files: position, normal, blend indices (`D3DCOLOR`), one texture coordinate set and
  a tangent, all float, 48 bytes. 6 files (the tanks and AAVs with `animated` materials) add a
  second set, 56 bytes. Every file is a triangle list. The blend indices' bytes are the part (byte
  0), unused, the bitangent's flip (byte 2) and the UV matrix index (byte 3), as `RaShaderBM.fx`
  reads them; 177 files have more than one part, 15 the most (26).
- **Animated texture coordinates.** In those six files the animated materials' vertices with UV
  matrix 1 and 3 hold a few pivots in set 0 (the road wheels' centres) and per-vertex offsets in set
  1; 2, 4, 5 and 6 hold a zero offset (the tracks, which scroll). Retail computes
  `uv = set 0 + M(set 1)` with `M` the matrix's upper three rows, which became the scene's texture
  transforms and the standard surface's `animationSet`. Non-animated materials in the same files
  hold (65535, 0) in set 1, so the animation must be the material's choice, not the geometry's.
- **Techniques.** `colormapgloss` 662 of 1,547 materials (all lods), plain 492, `envmap` with or
  without gloss 287, `alpha_test` with `colormapgloss` 45 (the colour-keyed test), `cockpit` 49,
  `animated` 35, `alpha_one` 11 (the `objects/common/glow` coronas).
- **GI maps** (the last texture when `m_extraMap`): 287 material slots, mostly `_w`, `_wreck` and
  `_s` maps. Over the 60 distinct files the mean chroma is 0.005 to 0.095, so they are grey; two
  are not GI maps at all (a `_deb` normal map and a colour map bound by the slot rule), and where
  the rule picks the SpecularLUT none is used.

Choices made here, each within the scope:
- **Parts as joints.** A vertex names its part, and parts are placed by the engine's matrices, so a
  bundled mesh became the first jointed mesh rather than an instance per part: materials span
  parts. Joints are world-space matrices with previous values, set every touch (M3.6 found 36 of 57
  part matrices changing per frame in view), and skinned meshes (M3.12) use the same input with
  weights.
- **World bounds.** Part vertices are in their own part's space, so neither the file's lod bounds
  nor any placement by part 0 encloses a vehicle. The touch places each part's own box by its
  matrix and hands the union to the scene; the culling pass and the level choice use it.
- **GI map as a colour multiply** (detail colour on set 0), not occlusion: retail multiplies
  diffuse and specular by it, and occlusion touches only the ambient, so a burnt wreck would look
  clean in the sun.
- **Colour-keyed cut-out** (`alphaFromBrightness`) for the 45 `alpha_test` + `colormapgloss`
  materials, whose alpha is gloss: retail tests the colour's brightness against 15/255
  (`_HASDOT3ALPHATEST_`).
- **Blended index orders.** Only the first of a blended material's `m_u2` view-sorted index orders is
  drawn.
- **First person** is two overlay layers, since retail draws a mesh with an FOV override with the
  second render view and the local vehicle's interior with the main one; both after a depth clear.
  The depth-only queue holds only first-person depth for early rejection, so it is not mapped.
- **Ambient.** The sun factor retail derives from the simple shadow map at part 0 is the instance's
  sun visibility; under a roof its sky visibility is 0.35 (by eye). The hemi map's ground colour is
  not read: M6 decides on ambient, and the GPU-only hemi texture would need a native ambient map in
  the frame for one renderer's content.
- **Not drawn:** the `alpha_one` glows (M6, with the flares), point lights and dynamic shadows (M6).

Checked:
- The fly-over on Dalian Plant (single player, 16 players with bots): 194 bundled templates imported,
  657 standard material instances, 2 additive parts left out, none failed. No validation messages.
  The tanks, artillery, jeeps and launchers at the bases draw assembled (turrets, roof guns,
  tracks, wheels).
- Close-up views of those vehicles from the spawn screen.
- `tools/rendvk/reload.txt` on Dalian Plant: loads, reloads and quits through the menu with 0
  validation errors and 0 warnings over 6,016 presents; both unloads leave the scene with 0
  instances (375 meshes stay with their templates).
- `tools/rendvk/karkand-views.txt` on Strike at Karkand: 190 bundled templates imported, 574
  standard instances, none failed, no validation messages; the town draws. No bundled mesh is
  singled out in those views. (Its south and west captures come out the same; the script, not this
  task.)
- The D3D9 flavour builds (`bf2_client`, `BF2_REND_VK` off).
- `tools/rendvk/spawn.txt` on Dalian Plant (two runs): a Special Forces soldier spawns at
  Construction Site, and the first-person rifle and pistol draw in the overlay layer with the
  second render view (the FOV override); quits through the menu with 0 validation errors and 0
  warnings over 5,290 presents.

Not checked: the local vehicle's interior (the other overlay layer; the script does not enter a
vehicle), the animated tracks (only a moving tank sets its UV matrices), blended cockpit glass from
the inside, a destroyed vehicle's wreck and its GI map, and the MSVC gates (not available on this
machine). Frame times are M3.13's.
