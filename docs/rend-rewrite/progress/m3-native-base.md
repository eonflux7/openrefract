# M3: Native base

Goal and done condition: see [PLAN.md](../PLAN.md).

Status: `[ ]` todo, `[~]` in progress, `[x]` done (commit), `~~struck~~` dropped.

## Tasks

- [x] **M3.1 Per-frame census.** Done: see the notes below; the streaming scan is a preload, not a release (notes). Before designing the scene, find out how the engine drives the
  renderer each frame and what it expects back. Read and trace: how `ObjectManager` fills the
  `ObjectDrawer`'s visible and draw sets, `updateVisible`, `draw`, `submitObjectTree` and the
  geometry calls they make, where each instance's transform comes from and when it changes; when
  geometry instances are created and destroyed (templates' instance creation, object
  destruction, map unload); which instances never move. List every reader of the CPU visibility
  outside drawing (`getObjectVector` and the like: animation, LOD, sound or game code that asks what
  is visible), and whether the vectors are the engine's input to the renderer or a result it reads
  back. Readers outside drawing still need their answer once the GPU culls. The default is the
  culling pass's per-instance visibility, read back a frame late without waiting (decision 4); a
  cheap CPU test on bounds is kept only for a reader that needs the answer in the same frame.
  Retail's walk is not kept for them. For each reader, where its answer comes from: the engine's own
  distance or relevance test (as `Emitter::handleVisualUpdate` stamps `m_visibleFrame` from the view
  distance), which stays as it is, or the renderer's culling, which then gets its answer as decision
  4 sets out. The renderer's own readers, such as the streaming release that frees a template's device
  resources from its instances' draw and visibility stamps (`BF2Render.cpp`), are replaced by the
  GPU scene. For bundled meshes, how their parts' transforms arrive (wheels, turrets, doors); for
  skinned meshes, where the bone matrices are, when they are final for the frame, and whether the
  engine computes them (or picks an animation LOD) only for instances the renderer marked visible;
  the first-person queues' own projection. Result: the scene's registration and update hooks, how
  readers outside drawing get their visibility answer, and revisions to the tasks below.
- [x] **M3.12 Content census.** Done: see the notes below. Before designing the materials, read
  what vanilla content holds. `tools/rendvk/mesh_materials.py` reads every static, bundled and
  skinned mesh as the loaders do and reports each material's layers, the texture coordinate set each
  layer reads, its range, the texture sizes and the placements in the levels' `StaticObjects.con`.
  Result: the native material's inputs, what the import layer converts, where trees are drawn, and
  revisions to M3.2 to M3.11.
- [ ] **M3.2 Material system.** The native material system (decision 1, the layering rule). Shading
  models with typed parameter blocks: the standard surface and terrain. The standard surface takes
  base colour, normal, roughness and metalness, occlusion, an optional detail map (colour and normal
  on a texture coordinate set and tiling of its own) and an alpha mode (opaque, cutout or blended).
  Terrain is a general layered model (M3.8). Foliage, water, particles and decals come with their
  content in M5. Material instances are persistent: created when content loads, kept in a GPU
  material buffer with bindless textures, freed when the content unloads, never rebuilt per frame.
  The parameter layouts are written once and shared by C++ and Slang (generated, or checked by
  reflection when the pack is built), not kept in sync by hand. Pipelines are one per shading model
  and pipeline state (blend, cull, depth), made when a level loads. Everything is shaded in linear
  space. Shading modules the retail layer owns (M3.4) are models of their own with their own blocks;
  no native model knows them. Whether new content gets a material file format of its own is noted
  here and decided later; the instance structure must not depend on retail's. Result: a README
  section, `Code/RendVk/Material/` and the shader modules.
- [ ] **M3.3 PBR shading baseline.** The standard surface lit by the sun as a directional light,
  with diffuse ambient from the sky and specular ambient from an environment cube, and with occlusion
  and shadow inputs. The cube is captured from the scene's own sky when the level loads and
  prefiltered (decision 8); the capture takes whatever sky draws, so M6's atmosphere replaces the
  dome without changing it. Specular occlusion from the occlusion input keeps sheltered surfaces
  from reflecting the open sky. An exposure and a standard filmic tonemap replace the
  clamp, so PBR output is viewable; M6 settles the look. The sky moves into the same light units so it
  sits with the scene. Checked against a reference (a furnace test and a few known materials), not
  against retail.
- [ ] **M3.4 Retail import: static meshes.** The retail layer's import for static meshes, the only
  code that knows their technique names. At template load each retail material becomes a native
  material instance: base to base colour (sRGB decoded to linear); detail and its normal map to the
  detail map, which covers 65% of the materials completely (M3.12); alpha test to cutout; parallax
  detail to plain detail; roughness and metalness from the surface-class table (decision 11), with no
  search for a gloss source in static content. Dirt and crack, in 21% of the materials, read tiling
  texture coordinate sets of their own and cannot be baked at load (M3.12), so they go to a retail
  surface module that the import layer owns: it composites base, detail, dirt and crack per pixel
  from their sets and hands the standard surface's inputs to the native lighting. The baked
  lightmap's channels become the instance's occlusion and shadow inputs, through its atlas offset;
  no material reads the lightmap itself, so M6 can replace the baked lighting (README, decisions).
  The levels' `Envmaps/EnvMap0.dds` is not loaded (decision 8). The translation is tuned by eye
  on several maps; retail's look is not matched. The retail-shaped parts of the M2 queue
  (`queue::Material`'s feature bits, `queue::Lighting` and the retail formulas in `mesh.slang`)
  leave the build, and so do the leaf and trunk arms: no vanilla static object reaches them, since
  every tree is overgrowth (M3.12, M5).
- [ ] **M3.13 Engine adapter.** The retail layer's side of the frame (the layering rule). Built
  after M3.5's scene API and counters, which it feeds. In the Vulkan build the `ObjectDrawer` is
  replaced by an adapter created in its place (the `dice.hfe.geom.ObjectDrawer` factory, created by
  `Renderer::initialize`). Its callers reach it through the drawer's hand-built table by offset (the
  world half's `+0x18`, the overgrowth's `+0x38` and the overgrowth's and undergrowth's `+0x3C`), so the
  adapter keeps every slot at its offset, or those callers become typed calls in the same change. Code
  that reads the drawer's fields directly gets a behaviour of its own: the `ObjectDrawer.*` console
  rows (`Geom/ObjectGeometryConsole.cpp`) log and refuse when set, since nothing reads them, and the
  culling overlay (`BF2Render.cpp`, `+0x70` and the counters) shows the adapter's own counts or logs
  and is skipped.

  The engine-facing half stays recovered code. The grid queries, the visual update (with its x87
  distance arm and the shared alternate-frame tick) and the per-object call (`objectDrawerDrawObject`:
  the decal call, the transform push, the absolute transform of part children) move out of
  `Geom/ObjectDrawer.cpp` by the README's porting method and are shared by both flavours. So does the
  ECCore event handler the constructor registers, which switches the visual updates to alternate
  frames (`m_byte0C`). The adapter calls them in retail's order (M3.1): the grid query for the visible
  set, the visual updates on its `0x1000` objects, the per-object call, then the same for the draw set.
  Retail's geometry-key sort, occluder volumes and per-geometry `+0x18` walk are not reused. Before the
  sort goes, check that no visual update depends on its order: the comparator is already not a strict
  weak ordering (`[PLATFORM]` in `ObjectDrawer.cpp`), and the soldier reading its weapon's LOD
  (`SoldierAnimation.cpp`) and the vehicles' parts are the cases to read.

  At the deferred point the adapter walks each object's geometry chain (`+0xCC`) and hands the native
  scene the frame's update in the scene's own terms: which instances are live, their changed
  transforms, part matrices and bones, the variant they draw (M3.14) and whether they draw in first
  person. Every translation is the adapter's: the geom index and an explicit LOD become the mesh and
  variant; the FOV override, and a bundled mesh of the local player's vehicle in first-person view
  without the top-down camera (`BundledMeshDraw.cpp`, decided every frame), become first person; the
  geometry's flags (`updateFlags` `+0xC0`) become the native states they mean, named here when they are
  read; the excluded part becomes a hidden part; and a bundled mesh whose part 1 holds the zero-matrix
  marker gets part 0's matrix in every part, as retail's draw does (`BundledMeshDraw.cpp`). Geometries
  that are not meshes (the compiled roads, whose `+0x18` is `addToRenderQueue`) are logged once and
  skipped until M5.

  Instances are registered in the scene when their owner is set and their template is loaded
  (`setOwnerObject`, the template's `postLoad`) and removed in the mesh's destructor; these are the
  only hooks in shared files. Changes (geom, explicit LOD, FOV, first person, flags, excluded part, UV
  transform, opacity) are found when an instance is touched, by comparing with what was last handed
  on, since every drawn instance is touched each frame in M3 (M3.5). Setter hooks wait until M6 stops
  touching statics.

  The drawer's other callers: the overgrowth and undergrowth occlusion queries (`+0x38`, `+0x3C`)
  answer "not occluded", which is retail's own answer for an empty occluder set
  (`ObjectDrawer.useOcclusion 0`), until M5. The editor's entry points (`+0x1C`, and `+0x20`, which
  `IRenderer::renderScene` `+0x2C` and `slot_0x34` also reach) log `[FRONTIER]` with their qualified
  name, flush stderr and abort; the editor stays on `RendDX9`. No caller of those two `IRenderer`
  slots exists outside the renderer in this tree; callers in other images are not checked.

  Without retail's occluders the engine also runs the visual updates of what they hid: soldiers and
  bundles animate, and emitters behind buildings keep spawning. The cost, animation and particles both,
  is measured on Strike at Karkand (48 occluder buildings) with bots, on the test port. Check: on the
  same fly-over, the D3D9 flavour with `ObjectDrawer.useOcclusion 0` and the adapter give the same
  per-frame counts of visual updates, transform pushes and set members. Result: a README section and
  `Code/RendVk/Adapter/`.
- [ ] **M3.5 GPU scene.** The persistent native scene (decision 2): instances registered once with
  their geometry, material instances per part, bounds, levels of detail and transform, in GPU buffers.
  Static data (geometry, materials, bounds, a transform that does not change) is uploaded once; each
  frame only the adapter's update travels: the live list and the changed matrices. The scene's API
  names no retail concept; registration, removal and changes come from the adapter (M3.13). Static
  meshes move onto it, and their per-frame draw walk (`drawVanilla`) and the streaming preload scan
  leave the Vulkan build. Invariants: matrices are copied during the frame's update, never read later
  through the pointers retail keeps (the frame interpolator restores the real transforms in
  `postRender`); each instance keeps its previous transform (motion vectors, M6); every instance needs
  an update to draw in M3, because hiding happens on object flags that only the engine's walk sees
  (the object cache, a destroyed object's `OFIsVisible`; M3.12 notes), and M6 decides how statics
  leave the per-frame list. A map unload empties the scene: the reload script requires exactly zero
  instances, cached objects included. The counters come first (live instances and changed matrices
  per frame, per mesh type), on a populated map with bots and vehicles.
- [ ] **M3.14 Generated levels of detail.** Distance levels of detail are generated from each geom's
  LOD 0 at import with meshoptimizer (decision 10), vendored and pinned as VMA is, and retail's
  distance LODs are not imported. Each generated level records its simplification error, so the
  culling pass (M3.6) selects by projected error. A bundled mesh is simplified per part, since its
  parts move on their own, and borders between parts and between materials are locked; skinned
  meshes keep their bone indices and weights, which simplification preserves because it only
  collapses onto existing vertices. The generated levels keep LOD 0's texture coordinates and so
  read LOD 0's lightmap. The LODs the engine selects explicitly are content states, not distance
  levels: a weapon's hide LOD (`SingleFireComp`, `DefaultZoomComp`), the empty RPG
  (`SoldierAnimation.cpp`) and a vehicle's cockpit LOD (`Camera.cpp`). The import layer keeps every
  authored LOD as a variant the adapter selects explicitly, drawn as authored; automatic selection
  (-1) uses the chain generated from LOD 0. The load-time cost is measured on the M3.11 maps, and the
  results are cached with the effect cache if it is too high.
- [ ] **M3.6 GPU culling and indirect draws.** A compute pass over the frame's live list tests each
  instance's box against the frustum, picks its level of detail from M3.14's chain by projected error
  (or the authored variant when the engine set one) and writes the draws per pipeline, drawn with
  indirect count draws. The distance cull and fade are the
  engine's, applied before the adapter's list, until M6 sets the draw distance with the fog (PLAN.md).
  The transparent bucket is a small CPU list sorted at update time: fading instances and blended
  materials (1 static and 61 bundled in vanilla, mostly glass and cockpits; M3.12). Statistics of
  instances, draws and triangles come back for the timing file.
- ~~**M3.7 Occlusion culling.**~~ Moved to M6 (decision 6): retail's occluders are sparse (0 to
  49 occluder buildings a map), a map has 175 to 1,813 statics for the M3 scene, and occlusion pays once
  the trees (M5) and longer draw distances (M6) arrive. The scene and the culling pass leave room for
  two-phase culling.
- [ ] **M3.8 Terrain material.** The native terrain shading model (decision 3): a general layered
  model, each layer a standard surface (base colour, normal, roughness) blended by weight maps, with
  a far colour and occlusion and shadow inputs. It takes only a world position, a normal and the
  terrain texture coordinates, so M4 uses it unchanged, and new content can give layers full PBR
  data. The import layer maps retail's terrain onto it: the colour map, the detail layers and their
  weights, the low-detail texture and the lightmap. Drawn on the retail patch geometry and CPU culler
  exactly as M2.9 left them, which stay in the retail layer until M4 replaces them; the terrain does
  not join the GPU scene. The hemi map is imported where the meshes that read it need it (M3.9).
  Compact terrain is not ported unless vanilla content uses it (decision 12): the load logs the
  compact flag, and if no vanilla level sets it, that arm logs and stops.
- [ ] **M3.9 Bundled meshes.** The import layer puts the template's geometry into the pool in a
  packed layout of the renderer's own (vanilla uses one vertex declaration for 500 of its 506 bundled
  files; M3.12), not through retail's buffer build. Materials: colour to base colour, roughness and
  metalness from the surface-class table, with the gloss in the colour map's alpha (the
  `colormapgloss` techniques) varying roughness within the class's range (decision 11), the normal
  map, the GI map
  (133 materials; retail multiplies diffuse and specular by it) to occlusion (whether the maps are
  coloured is checked here), the alpha modes to cutout and blended, and animated UVs (6 materials) to
  a per-instance UV transform. The SpecularLUT is dropped, and the env-mapped techniques need no
  translation (M3.3's specular ambient). Instances come through the adapter with a transform per part
  (M3.13). The depth-only queue (`RSMTZOnly`), transparency and the first-person draws go with them:
  first person uses the renderer's second view (`+0xD4`) and draws after the world. Before the
  depth-only queue is mapped, find what content reaches it; if it masks surfaces (water inside
  hulls, for example) it becomes a native depth-mask material. The terrain's hemi map becomes a
  general ambient input for these meshes: sky visibility and ground colour over the terrain, read at
  the instance's position, so a vehicle under a building or in a valley is not lit by the open sky
  before M6 has shadows and ambient occlusion. M6 decides whether its lighting replaces it. Meshes drawn as
  particles (`MeshParticleMesh`, most of `effects/`) are M5. Vehicles and props draw on several maps.
- [ ] **M3.10 Skinned meshes.** The import layer puts the geometry into the pool in a packed layout
  of the renderer's own (two bones per vertex in vanilla). The engine's bone matrices (the pointer
  `setBoneTransforms` stores, final before the deferred point) are copied in the adapter's update into
  a bone buffer, and the meshes are skinned on the GPU by a compute pass into a per-instance vertex
  range, since several passes use the skinned vertices (first person, M6's shadows, motion vectors);
  the per-part palette multiply moves there too. Materials: colour and normal; the object-space
  normal maps (19 of 34) are converted to tangent space at import, and the four shared by two meshes
  are checked to agree. Soldiers draw, including in first person.
- [ ] **M3.11 Close.** On Dalian Plant, FuShe Pass (clouds, hills) and Strike at Karkand (a 513 grid,
  a town, 48 occluder buildings), with bots and vehicles: the scripted fly-overs validation-clean with
  synchronization validation, each with a long shallow view for the transparent bucket; Release frame
  times against M2.11's with the CPU parts listed, including the adapter and the visual updates; a map
  reload with the zero-instance check; the menu over the scene; the D3D9 flavour still builds; and the
  summary written. No map draws trees until M5, since every vanilla tree is overgrowth. The close
  reports whether M3.8's load log found compact terrain in any vanilla level.

## Decisions

Owner decisions, 2026-11-27 (also in the README's decisions).

1. **A native material system with a retail import layer.** The renderer's materials are its own:
   PBR metal/roughness, shaded in linear space. Retail content is translated into them when it
   loads, and that translation is the only code that knows retail's technique bits. New content can
   later use the material system directly. Retail's look is not matched.
2. **A persistent GPU scene in M3.** Instances are registered once and culled, LOD-selected and
   drawn from the GPU; the per-frame draw halves of the geometry renderers are replaced, not ported.
   The load halves stay as the import layer. Game state, physics, animation and the engine-facing
   interfaces are not touched; the engine's bone matrices are uploaded, not recomputed.
3. **Terrain shading now, terrain geometry in M4.** M3 gives the terrain its native material on the
   retail patch geometry; M4 replaces the geometry with a GPU-driven heightfield renderer. The
   material is written against position, normal and texture coordinates only, so M4 does not
   change it.
4. **Visibility for readers outside drawing comes from the GPU.** The culling pass writes a
   visibility bit per instance, and the CPU reads last frame's bits without waiting. It is free
   once the pass exists and includes occlusion; a CPU bounds test is kept only for a reader that
   cannot take a frame's delay (decision 2026-11-28). Amended by M3.1 and M3.12: no reader outside
   drawing needs it in M3, so the bits are not built. If they are, an answer read without waiting is
   up to two frames old, since the device keeps two frames in flight (`Gfx/DeviceImpl.h`).

Owner decisions, 2026-11-28 (also in the README's decisions).

5. **The layering rule** (README, Rules). Retail structure and behaviour live only in the retail
   layer: the import layer and the engine adapter (M3.13). Native systems are new, modular designs with
   general inputs that take better content than retail's; retail data that does not fit is converted
   by the retail layer, never worked around in a native system.
6. **Occlusion culling moves to M6.** M3.7 is dropped from M3: retail's occluders are sparse and the
   M3 scene is small. Two-phase occlusion culling comes with the trees and the longer draw distances.
7. **Trees and the foliage model are M5.** Every vanilla tree is overgrowth (M3.12), so M3 draws none
   and defines no foliage model; both come with overgrowth in M5.
8. **Retail environment maps are dropped.** No env-mapped technique is translated, and the levels'
   `Envmaps/EnvMap0.dds` is not loaded. The specular ambient cube is captured from the scene's own sky
   when the level loads (M3.3), so it agrees with the lighting and new levels need no authored cube.
   Specular occlusion from the occlusion input stands in for what the cube cannot know. M6 layers
   reflections over it: screen-space reflections traced on the depth pyramid that two-phase
   occlusion culling builds, local probes where the sky is wrong (towns, interiors), and ray-traced
   reflections from the GPU scene as an option.
9. **The sky dome is dropped.** A physical sky and atmosphere with clouds replaces it in M6, with the
   sun and its colours imported from the level's sky settings. Until then the M2 dome draws as it
   does, and no new work builds on it: M3.3's capture takes whatever sky draws.
10. **Retail's distance LODs are dropped.** Distance levels of detail are generated at import with
    meshoptimizer and selected by projected error (M3.14). The authored LODs the engine selects
    explicitly (weapon states, cockpits) stay as variants drawn as authored.
11. **Roughness and metalness come from a surface-class table.** Retail content has neither: its
    gloss is a specular-strength mask for a fixed highlight, so any conversion to roughness is a
    guess. The import layer classifies each material by its texture paths (metal, painted metal,
    concrete, wood, glass and so on) and takes roughness and metalness from the class, tuned by eye.
    Metalness is 0 except for bare metal, since paint is a dielectric. Gloss is not searched for in
    static content; the bundled meshes' gloss in the colour map's alpha, which is already known,
    varies roughness within the class's range.
12. **Compact terrain is ported only if vanilla uses it** (M3.8). The target is vanilla content.
13. **The lightmap's sun shadow is temporary.** Whatever M6 decides about baked lighting, the baked
    sun shadow gives way to the cascaded shadows; only the occlusion and indirect channels can stay.
    Nothing in M3 depends on the shadow channel beyond reading it as an input.

## Summary

Written when the milestone closes.

## Notes

### 2026-11-28 — M3.12 done: content census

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
  cannot be baked at load (M3.4).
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
  engine's walk knows which instances are hidden (M3.5).
- `BF2Engine` runs the frame interpolator's `interpolate`, then the render, then `postRender`, which
  writes the real transforms back (M3.5's copy rule).
- Templates can load after their instances exist (`GeometryTemplateManager.cpp`), but retail's
  bundled draw reads part 0 unguarded, so the transform is always set by the first draw. When part 1
  holds the zero-matrix marker, the draw points every part at part 0 (`BundledMeshDraw.cpp`).
- `ObjectManager::deleteAllRegisteredObjects` destroys cached objects too and stops if anything stays
  registered, so a map unload leaves no instance.
- Mesh particles have their own geometry class, and destroyable windows set their part pointers on
  state changes, so M3.1's finding that bundled parts are final after `draw` holds.

Changes to the plan: M3.2 to M3.11 rewritten under the layering rule; M3.13 (the engine adapter)
added; M3.7 moved to M6 and the trees to M5 (decisions 5 to 7).

### 2026-11-28 — M3.1 done

How the engine drives the renderer each frame, from reading the code (nothing was run; the counts
M3.5 needs are measured there). File references are to this tree.

**The frame.** `Renderer::renderFrame` (`RendDX9/BF2Render.cpp`, the fog block) calls the
`ObjectDrawer` three times. Before `beginScene` it sets the render view, then calls `updateVisible`
and `draw`; inside the world half it calls the deferred pass (`slot_0x18`). All the engine-side
work happens in the first two calls, and all the drawing happens in the third.

- `updateVisible` (`Geom/ObjectDrawer.cpp`) fills the visible set from
  `ObjectManager::getObjectsFromGrid(frustum, ...)`, the collision objects. It sorts the set by
  the geometry's key, then culls it against occluder volumes built from the static meshes' occluder
  records (`m_byte60`, on by default). Last it runs the visual update: `handleVisualUpdate(time,
  camera distance)` on every member with object flag `0x1000`. That flag has no name in the enum.
  `m_byte0C`, off by default, would make the visual update run only on alternate frames.
- `draw` walks the visible set with `objectDrawerDrawObject`. For each member that is neither
  disabled nor invisible, that function calls the attached decal object's `+0x0C(1)` and then
  `updateGeometry()`. A part child with no geometry of its own gets `getAbsoluteTransformation()`
  first. `draw` then fills the draw set from `getNoCollisionObjectsFromGrid`, culls it against the
  same occluders, runs the visual update on it, and walks it the same way.
- The deferred pass walks both sets and calls each geometry's `+0x18` draw (`StaticMesh::draw`,
  the bundled and skinned draws, the compiled roads), following the geometry chain through
  `+0xCC`. This is the per-frame draw walk: LOD, lightmap, parameter refresh, light gathering and
  queue entries.

**The vectors belong to the renderer.** The `ObjectDrawer` is in the renderer image, and
`ObjectManager` fills its two vectors only as the output of the query. Nothing in this tree calls
`getObjectVector` (`+0x24`). Nothing outside the renderer reads the geometry's draw or visible
stamps (`GeometryInstanceData` `+0x20` and `+0x24`) either. The engine depends on the visible set
in a different way: the drawer calls engine code for the objects in it. The query also has a side
effect of its own:

- **Distance cull and fade.** `ObjectManager::cullAndAddObjectHierarchy` and `setCullFade`
  (`Scene/Object/ObjectManager.cpp`) apply the distance cull, using the template's cull radius
  scale, the settings' distance cull constants and the view's zoom and far plane. They write the
  fade into the geometry (`m_float2C`, rate limited by the frame time) and push fade times base
  opacity through `setOpacity`, which is `StaticMesh::setFade` (`+0xF4`) and its bundled and
  skinned counterparts. An object whose fade reaches 0 is left out of the set together with its
  children. This runs every frame for every candidate, statics included.
- **Visual updates** (`handleVisualUpdate`), run only for objects in the set:
  - soldiers: animation applied to the skeleton, and the bone palette handed to the skinned mesh
    (below);
  - animated bundles (weapons, `AnimatedBundle`, `MaskObject`, `AntennaObject`): pose and
    bones;
  - `Rotor`: spin, and its geom switched by distance;
  - `SimpleObject`: animated UVs (`setUvTranslation`, `setUvTransformation`);
  - `Emitter`: stamps `m_visibleFrame` from the view distance, and hidden emitters stop spawning;
  - zip lines, ropes, ladders, wheel effects and projectile tracers.

  All of them must run before the deferred pass of the same frame. A soldier that comes into
  view with a one-frame-late answer would draw with last frame's pose, or with no bone palette at
  all the first time it is seen.
- **Transform push.** `Object::updateGeometry` (`Scene/Object/Object.cpp`) is lazy. A transform
  change sets the object's `0x40000000` flag and its children's (`setTransformationIsDirty`). The
  geometry is told only when the object is in the set (or at the load-time push,
  `GameLogic::loadUpdateComponents`, which pushes every registered object once), through
  `setGeometryTransformation` (`+0x50`). That call stores a **pointer** to the object's matrix,
  not a copy (`StaticMesh::setGeometryTransformation`, `Geom/StaticMesh.cpp`). The draw reads
  through the pointer. A part child's absolute matrix is recomputed only when something asks for
  it (`Object::getAbsoluteTransformation`), and the drawer's `getAbsoluteTransformation()` call is
  what keeps the visible vehicles' part matrices current.

So the readers outside drawing are the visual updates, the transform push and the fade. They need
their answer in the same frame, and they get it from the engine's own query: the grid culler, a
sphere test against the frustum per object and the distance cull. Decision 4's readback has no
reader in M3, and the culling pass needs to write no visibility bits back for M3. Two other
readers do their own work and stay as they are: `BF2FrameInterpolator`, which runs its own frustum
query for the mobile root objects (`Game/Main/BF2FrameInterpolator.cpp`), and the AI's queries.
The only result of the renderer's that the engine reads back is the LOD index:
`Soldier::applyAnimationsOnSkeleton` reads the active weapon's `getLod` for the empty-RPG case
(`SoldierAnimation.cpp`). That LOD is either one the engine set explicitly or the distance LOD of a
held weapon, which is 0. A CPU-side LOD that is no longer updated gives the same answer.

**Inside the renderer**, other readers of the drawer's state, each replaced or dropped:
- `isBoundsOccluded` / `isGeometryOccluded`: the overgrowth and undergrowth test their cells
  against the drawer's occluder volumes, which `updateVisible` builds only while `m_byte60` is on
  (M5).
- The streaming scan (`geometryStreamTick`, `streamTouchGeometry`) reads the draw and visible
  stamps. It is a **preload**, not a release: the template's `releaseDeviceResources` (`+0xAC`)
  calls `PreLoad` on the managed D3D9 buffers and textures of meshes about to come into view
  (`StaticMeshTemplate.cpp`, `BundledMeshTemplate.cpp`). In the Vulkan build everything stays
  resident, so the scan has nothing to do, and it leaves the build with the draw halves. The M3.1
  task text calls it a release; that was wrong.
- The light manager's shadow records (`+0x24`, `+0x28`) and point-light gathering happen inside
  the draws (M6).

**Instance lifetime.** The hooks are all in the renderer's own code:
- Creation: `SimpleObject` construction → `setGeometry` (`Game/Objects/Base/SimpleObject.cpp`) →
  the template's `createInstance` (`+0x24`), which inserts the instance into the template's
  `m_instances`. The instance is then attached as a component and given its owner
  (`setOwnerObject`, `+0x9C`). If the template's load is deferred, the template calls `postLoad`
  on each live instance once it loads. So registration in the scene has to wait for the owner and
  the loaded template.
- Destruction: the refcount drops to zero, and the destructor erases the instance from
  `m_instances` (`StaticMesh::~StaticMesh`).
- Map unload: the objects are destroyed, which releases their geometries. A cached object
  (`OFIsInObjectCache`) keeps its geometry but is hidden by its flags.
- Changes while alive, all through slots the engine calls: geom (`setGeom` `+0x6C`, used by
  destruction states, kits, rotors and the soldier's 1P/3P switch), an explicit LOD (`setLod`
  `+0x78`; weapons use LODs as states, -1 returns to automatic), the FOV override (`+0x10`),
  first person (`setFirstPerson`), excluded part, UV animation, flags (`updateFlags` `+0xC0`,
  armour) and base opacity.

**Which instances move.** No instance needs a static-or-moving label to keep its transform right.
Every change to a geometry's transform that the draw can see reaches the geometry through
`setGeometryTransformation` before the deferred pass, for every object in the set. Re-reading the
matrix behind the pointer on that call is therefore complete for single-geometry instances. Static
objects make that call once at load and again only if they move. Bundled parts and bones have no
such signal (below), so they are re-read every frame for the instances in the set.

**Bundled meshes.** `m_partTransforms` (`Geom/BundledMesh.h`) is an array of pointers into the
child objects' absolute matrices. `setChildPartGeometries` (`Game/Objects/Base/Bundle.cpp`) sets
it when the geometry is attached. An animated bundle repoints parts 1 and up at its skeleton's
bones (`BundledMesh::setBoneTransforms`). The armour component and mesh particles set single parts
(`setTransform` `+0x4C`), with `Mat4::getZero()` hiding a part (also
`bundledMeshZeroMatrix`). The matrices change in place, with no call to the geometry. They are
final after `draw` (the part children are in the set through the hierarchy walk) and are read at
the deferred pass.

**Skinned meshes.** `SkinnedMesh::setBoneTransforms` (`+0x54`) stores a pointer to the skeleton's
matrices and the bone count. `Soldier::applyAnimationsOnSkeleton`, from `handleVisualUpdate`, calls
it every frame for a soldier in the set, after setting the geom (1P or 3P) and the FOV override.
The bones are final before the deferred pass. The engine computes them only for soldiers in the
set with the `0x1000` flag, so an occluded or out-of-range soldier is not animated.
`updateBonePalettes`, in the draw, multiplies each part by its bone; that is renderer work, and it
moves to the GPU.

**First person.** A skinned or bundled mesh draws as first person when its FOV override is not
-1. A bundled mesh also draws that way when it belongs to the local player's vehicle and the player
is in first-person view without the top-down camera (`BundledMeshDraw.cpp`). First-person meshes
use the renderer's second view (`getRenderView2`, `+0xD4`). That view has the main view's matrix
and its own near and far planes (`Renderer::renderScene`); its projection is set by the engine.
They go to the first-person queues, which retail draws after the world.

**Other entry points.** `slot_0x1C` (every object in the grid) and `slot_0x20` (one object),
through `renderScene`, are used only by the editor's colour-map and lightmap burns
(`QuadPatchEditable.cpp`). M3 does not touch them.

**Result: hooks for the scene.**
- Register an instance when its owner is set and its template is loaded (`setOwnerObject`, the
  template's `postLoad`). Remove it in the mesh's destructor. Mark geom, explicit-LOD, FOV,
  first-person, flag, UV and opacity changes in their setters.
- Each frame, the engine's walk (`updateVisible`, `draw`) stays as it is. It is the engine's
  visual update, and it costs little (`ObjectDrawer` p50 0.01 ms, max 0.38 ms on the M2.11
  fly-over, most of it in the deferred pass). In the Vulkan build the geometry's `+0x18` becomes a
  touch: the instance joins this frame's scene list. If a transform was set since the last read,
  its matrix is copied into the frame's upload; for a bundled mesh the part matrices and for a
  skinned mesh the bones are copied too. A touch does no LOD, material or light work.
- The GPU draws an instance only if it was touched this frame. Membership in the engine's set
  already carries the object flags, the object cache, the distance cull, the fade and the
  animation, so this keeps the scene consistent with what the engine animated and placed. An
  instance that was not touched may have a stale transform: a vehicle that drove out of view still
  sits on the GPU where it was last pushed. Static data (geometry, materials, bounds, a transform
  that does not change) is uploaded once. Only the list and the changed matrices travel each frame.
- M6 draws static content beyond the engine's range (PLAN.md). Instances that never move and never
  change flags can then be drawn without a touch, with the GPU applying its own distance test and
  fade. The scene keeps a per-instance flag ("needs a touch") so that M6 can switch statics over.
  M3 keeps the flag set for everything.

**Maps for M3.11**, from the levels' `Sky.con` (`server.zip`) and `StaticObjects.con`:
- Clouds (`hasCloudLayer 1`): Daqing Oilfields, FuShe Pass, Mashtuur City, Operation Clean
  Sweep, Songhua Stalemate, Taraba Quarry, Zatar Wetlands.
- Most static objects named like trees: Dragon Valley 926, FuShe Pass 579, Zatar Wetlands 499 and
  Dalian Plant 291. The name match counts candidates only. M2.8 saw no tree enter the static-mesh
  draw on Dalian Plant although its tree templates load, so M3.4 checks it.
- Compact terrain: every level's `terraindata.raw` is version 26. The sizes give no sign of compact
  vertices: about 42 to 55 MB on a 1025 grid, 13 to 15 MB on a 513 grid. The compact flag sits
  behind the LOD tables, so it was not read here. M3.8 logs it at load; if no vanilla level is
  compact, that arm stays unreached, and the close says so.
- Chosen: **Dalian Plant** (the baseline), **FuShe Pass** (clouds, the most likely static trees,
  hills) and **Strike at Karkand** (a 513 grid, a dense town, a different sky and terrain size).
  The transparent bucket fills with any object fading at its cull distance. Each map's fly-over
  gets a long shallow view to reach it.

Changes to the tasks (marked "Revised by M3.1" above): M3.5's hooks, its per-frame touch and what
"static" means; M3.6's input (the touched list) and its distance cull (the engine's, until M6);
M3.7's effect on the engine's set; M3.9 and M3.10's part and bone sources and first person; M3.11's
maps.

### 2026-11-27 — M3 plan

Starting points, from M2 and a first read (nothing run yet; M3.1 checks it):

- What M2 leaves that this milestone replaces: `queue::Material` and `queue::Lighting`
  (`Queue/Queue.h`) are RaShaderSTM's feature bits and retail's static-mesh, leaf and trunk
  lighting; `mesh.slang` and `terrain.slang` light in gamma space with retail's formulas (twice the
  light times the colour); material records are rebuilt every frame, keyed by the retail material
  object; draws come from the per-frame walk (`drawVanilla`). The graphics layer, the geometry pool
  with vertex pulling, `mesh::Geometry`, the bindless table, the HDR reverse-Z scene, the load
  halves and the tooling stay.
- `ObjectDrawer` (`Geom/ObjectDrawer.h`) is in the renderer image. `ObjectManager` fills its two
  object vectors by reference (`getObjectVector`), so the engine side shares that structure; whether
  anything outside drawing reads the visible set is the first question for M3.1.
- The raw heightmaps M4 needs are in each level's `server.zip` (Dalian Plant:
  `HeightmapPrimary.raw`, 2,101,250 bytes, a 1025 by 1025 grid of 16-bit heights, and eight
  `HeightmapSecondary_*.raw`). Whether the client mounts `server.zip` and how the heights are
  scaled is checked when M4 starts.
- Milestone numbers changed (PLAN.md): log lines such as `scene::skip(..., "M3")` still use the
  old numbers until their code is next changed.
