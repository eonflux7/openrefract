# M3.2 Content census

Status: see the [index](../m3-native-base.md).

## Scope

Before designing the materials, read what vanilla content holds. `tools/rendvk/mesh_materials.py`
reads every static, bundled and skinned mesh as the loaders do and reports each material's layers,
the texture coordinate set each layer reads, its range, the texture sizes and the placements in the
levels' `StaticObjects.con`.

## Done when

The native material's inputs, what the import layer converts, where trees are drawn, and the
revisions to the later tasks are written down.

## Notes

### 2026-11-28 — done

What vanilla content holds, from `tools/rendvk/mesh_materials.py` over the client archives and the
levels' `StaticObjects.con`, and from reading the code it points to (nothing was run in the client).
All 1,635 mesh files (1,105 static, 506 bundled, 24 skinned) parse exactly to their last byte, so the
reader matches the loaders. Placements are matched to meshes by name and cover map statics only;
bundled meshes are spawned, so their placement counts mean nothing. 82 of 875 texture references
do not resolve, and their sizes are missing.

**Static mesh materials** (2,175 at geom 0, LOD 0):
- Layer combinations: base, detail and detail normal 1,419 (65%); with dirt and/or crack 451 (21%);
  base only 220; base and detail 49; parallax detail 18; a base normal map only 7. The normal map of
  retail statics is the detail layer's.
- Detail reads texture coordinate set 1 in all 1,937 materials that have it, and tiles in 84%. Dirt
  reads set 2; its coordinates equal the base's in 1 of 427 materials and the lightmap's in none of
  389, and they tile in 325 of 383 (the dirt textures are mostly 256 by 2048 strips). Crack reads set
  2 or 3. One texture holding every layer at its authored density over the dirt set would need about
  20k texels per axis at the median and is over 4096 for 400 of 451 materials, so dirt and crack
  cannot be baked at load (M3.5).
- Alpha: 1,967 opaque, 207 alpha-tested (147 of them vegetation), 1 blended.

**Bundled and skinned materials** have no layers: one texture coordinate set, a colour map (gloss in
its alpha for the `colormapgloss` techniques), a normal map (221 of 614 bundled, 34 of 35 skinned)
and the SpecularLUT. A further bundled map (133 materials) is bound as the GI map, which
`RaShaderBM.fx` multiplies into diffuse and specular. 80 bundled materials are env-mapped, and each
level ships `Envmaps/EnvMap0.dds`. 61 bundled materials are blended (glass, cockpits). 6 animate their
UVs. 19 of 34 skinned normal maps are object-space (`_b_os`); 17 of the 21 textures belong to one
mesh and 4 to two. Bundled meshes with an empty technique are mostly under `effects/` and
`weapons/`; the effect meshes are drawn as particles (`MeshParticleMesh`, M5).

**Vertex layouts.** Vanilla uses eight vertex declarations, all float: one per mesh type, with the
statics differing only in the number of texture coordinate sets (1 to 5). Skinned vertices carry one
weight and two bone indices. Skinned meshes have 7k vertices at the median and 32k at most.

**Trees are overgrowth.** All 7,098 vegetation placements in the 22 maps carry `Object.isOvergrowth
1`; none is a plain static object. At load `addStaticObjects` (`Geom/Overgrowth/OverGrowthLoad.cpp`)
turns them into overgrowth patches, and the near trees are drawn by `OverGrowth::render`, which the
Vulkan world half skips. That is why M2 saw no tree on Dalian Plant, where 401 of the 907 statics are
trees. The M3.1 notes' count of objects named like trees was by name and does not show this.

**Occluders.** 54 `.occ` occluder files exist (Objects and Booster), placed 0 to 49 times a map:
Dalian Plant 7, FuShe Pass 5, Strike at Karkand 48, Operation Road Rage 49. A map has 175 to 1,813
non-tree statics.

**From the code, for the scene and the adapter:**
- Every caller of the `ObjectDrawer` is in the renderer image: the renderer (`setRenderView`,
  `updateVisible`, `draw`, the deferred pass), the editor's burns through `renderScene` (`+0x1C`,
  `+0x20`), and the overgrowth and undergrowth occlusion queries.
- Hiding is done on object flags that the geometry never sees: the object cache sets `0x20`
  (`Object::disableCachedObject`), and `ArmorGLComp` hides a destroyed object with one geom through
  `OFIsVisible`. The geometry's own `updateFlags` (`+0xC0`) carries its own flags. So only the
  engine's walk knows which instances are hidden (M3.6).
- `BF2Engine` runs the frame interpolator's `interpolate`, then the render, then `postRender`, which
  writes the real transforms back (M3.6's copy rule).
- Templates can load after their instances exist (`GeometryTemplateManager.cpp`), but retail's
  bundled draw reads part 0 unguarded, so the transform is always set by the first draw. When part 1
  holds the zero-matrix marker, the draw points every part at part 0 (`BundledMeshDraw.cpp`).
- `ObjectManager::deleteAllRegisteredObjects` destroys cached objects too and stops if anything stays
  registered, so a map unload leaves no instance.
- Mesh particles have their own geometry class, and destroyable windows set their part pointers on
  state changes, so M3.1's finding that bundled parts are final after `draw` holds.

Changes to the plan: the open tasks rewritten under the layering rule; the engine adapter (now
M3.7) added; occlusion culling moved to M6 and the trees to M5 (decisions 5 to 7).
