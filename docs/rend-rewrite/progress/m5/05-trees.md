# M5.5 Trees

Status: see the [index](../m5-world.md). After M5.3 and M5.4.

## Scope

The vanilla trees, drawn where the level places them (decisions 1 and 2).

- **The overgrowth adapter.** The Vulkan flavour replaces the overgrowth's translation units with an
  adapter object, as M4.6 did the terrain's: the class the engine creates and its console rows stay,
  with retail's semantics where they mean something native (the view distance becomes the trees'
  fade distance); its load reads what the trees need and nothing else. At load it adopts each
  object with `getIsOvergrowth` as retail does (the geometry component cleared, so the engine
  adapter's walk does not touch it) and registers its geometry once as a scene instance with the
  object's transform, the view distance converted into the instance's cull size from its radius
  (decision 11, M5.2). `OvergrowthShadowmap.raw`
  becomes each instance's visibility (`setVisibility`: sun f², sky f, sampled once at load), as M5.1
  found it worth keeping; M6 decides whether its cascades replace it near the camera. Nothing
  is handed to the scene per frame. Instances leave with the level.
- **The import.** The static import translates the trees' vegetation techniques (leaf and trunk) into
  the foliage surface and the standard surface, with the wind weights M5.4 sets.
- The adapter's occlusion queries (+0x38, +0x3C): M5.1 found nothing calls +0x38 outside the drawer
  and only the retail undergrowth render calls +0x3C, so they go with the retail render.

## Done when

On the M4.7 maps every tree object draws at its placement with its collision (checked by walking
into trees and by a script comparing instance transforms with the objects'), validation-clean, with
the trees' GPU time and the scene's instance counts recorded, and a reload leaving no tree instance
behind.

## Notes

### 2026-11-30 — done

Built as the scope says (README: Trees, Retail import's Vegetation, Material system's foliage
surface, Engine adapter):

- **The adapter** (`Adapter/Overgrowth.cpp`) replaces the five retail overgrowth translation units
  in the Vulkan flavour and defines the class `OverGrowth.h` declares. The retail bodies both
  flavours need moved byte for byte into `Geom/Overgrowth/OverGrowthTables.inc` and
  `OverGrowthShared.inc`; the retail units gained one include line each, and both still compile in
  the D3D9 flavour (`rend-d3d9-check`, all six object variants). At the pre-load each
  `isOvergrowth` object is adopted (geometry component cleared, as retail's `addStaticObjects`); at
  the post-load each becomes one GPU-scene instance with its cull size (radius over the view
  distance) and its visibility from `OvergrowthShadowmap.raw` (sun f², sky f). `render` changes the
  instances only when `renderer.drawOvergrowth` or the view distance changed; `clear` removes them.
  `Overgrowth.preLoad` is run by every level's `Overgrowth.con`, not only the editor: it logs what
  it skips.
- **The census was wrong about the leaf occlusion.** Retail's per-vertex leaf value (the cell
  vertices' position w) is the tree's shadow-map sample written into the far cells' packed
  vertices, not a property of the mesh; the trees carry it as their instance's visibility, and
  their `foliage` attribute's occlusion is 1.
- **The import.** Leaf materials (a vegetation template's non-tiled ones) become foliage surfaces;
  bark stays standard. Wind weights from the height alone (bend y²/512, leaf flutter up to 4 cm,
  ramped over the lowest 3 m); every variant's bounds and each tree's cull radius grow by the
  wind's reach (M5.4's left-over).
- **Volume normals.** The trees' normals point out of the crown (retail's vegetation pass), not off
  the cards. Used as they are, the pines seen edge-on took a grazing Fresnel reflection of the sky
  and looked frosted. Two runs compared: environment specular off for foliage (an experiment,
  reverted) and the normal leant halfway towards the card's own face as seen (kept,
  `kFoliageVolumeNormals`, `SurfacePoint.backFace` added for it): the second keeps the crowns'
  volume shading and gives the needles a leaf's view-dependent terms. Transmission 0.35, colour
  (1, 1, 0.6), roughness 0.8, by eye.
- **Drawer `+0x38`** (geometry occlusion) had only retail's overgrowth cells as callers; it now logs
  `[FRONTIER]` and aborts. `+0x3C` still answers "not occluded" for the undergrowth until M5.6.
- **Fly-overs** now draw swaying trees, so their headers hold the wind's time
  (`BF2_REND_VK_WIND_TIME=100`, M5.4's left-over).

**Checks.** `tools/rendvk/trees.txt` (new, Dalian Plant, `BF2_REND_VK_TREE_CHECK=1`) passes: 752
trees of 13 templates adopted, 752 instances, 0 not made; every check line 752 live, 0 transforms
differ, 0 objects gone, 0 with a geometry again, 752 with a collision mesh; the captures show the
stands lit from the front, side and behind, the sway between two captures half a second apart, the
far stand culled at `Overgrowth.viewDistance 150` and every tree gone with
`renderer.drawOvergrowth 0` and back with 1. With the check on, `reload`, the three fly-overs,
`foliage` and `scene-views` pass (6/6), validation 0 errors and 0 warnings each: FuShe Pass 2,392
trees of 21 templates, Karkand 747 of 21, every check clean, and every level's instances removed
at its unload (`reload`: 752 removed, 752 registered again, 752 removed at quit). The captures
match their baselines (fly-overs max 3.0, 5.0 and 1.5 against the threshold of 6; reload 1.4).

The collision was checked through the objects (each adopted tree keeps its collision mesh, and the
adoption touches only the geometry component, as retail's does), not by walking a soldier into a
tree: no script steers a soldier yet.

**Cost.** Release, each fly-over without captures and with `exec game.lockFps 0`, the path from
`spawn-screen` on (`frametimes.py --skip loading,loaded,menu,quit`), once as is and once with
`renderer.drawOvergrowth 0` (ms, p50 / p95 / p99 / max):

| Map, path        | Interval                   | CPU                        | GPU                       | Scene pass (GPU)          |
| ---------------- | -------------------------- | -------------------------- | ------------------------- | ------------------------- |
| Dalian, trees    | 1.24 / 1.92 / 2.32 / 18.15 | 0.55 / 0.90 / 1.15 / 18.11 | 1.14 / 1.75 / 2.02 / 2.92 | 0.91 / 1.49 / 1.75 / 2.53 |
| Dalian, none     | 1.18 / 1.74 / 2.06 / 3.42  | 0.53 / 0.88 / 1.17 / 3.18  | 1.07 / 1.62 / 1.87 / 2.52 | 0.87 / 1.37 / 1.60 / 2.16 |
| FuShe, trees     | 1.37 / 1.96 / 2.42 / 5.69  | 0.74 / 1.22 / 1.60 / 3.46  | 1.31 / 1.70 / 1.89 / 2.49 | 1.08 / 1.49 / 1.66 / 2.25 |
| FuShe, none      | 1.15 / 1.64 / 2.06 / 2.51  | 0.67 / 1.08 / 1.48 / 2.31  | 1.04 / 1.49 / 1.61 / 1.73 | 0.82 / 1.11 / 1.36 / 1.50 |
| Karkand, trees   | 1.12 / 1.74 / 2.18 / 4.07  | 0.58 / 1.07 / 1.55 / 4.00  | 1.01 / 1.50 / 1.80 / 2.52 | 0.79 / 1.01 / 1.38 / 1.90 |
| Karkand, none    | 1.04 / 1.44 / 1.92 / 3.16  | 0.54 / 0.88 / 1.07 / 2.35  | 0.95 / 1.35 / 1.75 / 2.12 | 0.73 / 0.96 / 1.39 / 1.76 |

The trees cost 0.04 / 0.26 / 0.06 ms of the scene pass at the median (0.12 / 0.38 / 0.05 at p95),
FuShe Pass's 2,392 trees the most; the cull pass stays at 0.02 ms. The CPU's scene walk is
unchanged (Dalian 0.13, FuShe 0.23 and 0.21, Karkand 0.16 and 0.15 ms at the median): the trees
are not walked. Dalian's one 18 ms frame is a CPU frame in `slope-walk`, not the GPU's.

Scene counts (p50 / max per frame, trees / none): instances 1,372 / 1,372 on Dalian (752 trees),
3,527 on FuShe, 1,898 on Karkand; shown 1,372 / 620, 3,527 / 1,135, 1,898 / 1,151; visible 85 / 25
(max 331 / 244), 186 / 37 (382 / 120), 137 / 97 (208 / 182); triangles 65k / 44k (265k / 188k),
166k / 61k (362k / 168k), 93k / 73k (144k / 136k); bin draws (capacity) 3,629 / 1,797, 11,445 /
3,399, 4,792 / 2,879. Hiding the trees changes up to 575 KB of instance data once.

Left for later tasks:

- M5.12 starts from these numbers: on FuShe Pass the trees roughly double the scene's triangles at
  the median and are its largest share; the scene's generated levels stand in for retail's `_lod`
  templates until then.
- Normals are not bent with the wind (M5.4).
- Other cut-out content (fences, nets) stays standard surface without coverage-preserving mips;
  only the trees' leaves opt in.
- The trees' shadow-map visibility is used everywhere; M6 decides whether its cascades replace it
  near the camera, and the overgrowth's shadow collection is M6's.
