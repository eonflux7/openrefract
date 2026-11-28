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
- [ ] **M3.2 Material system.** The native material system (decision 1). A small set of shading
  models, each with a typed parameter block: standard surface (PBR metal/roughness), foliage, and
  terrain; water, particles and decals are reserved for M5. Material instances are persistent:
  created when content loads, kept in a GPU material buffer with bindless textures, freed when the
  content unloads, never rebuilt per frame. The parameter layouts are written once and shared by C++
  and Slang (generated, or checked by reflection when the pack is built), not kept in sync by hand.
  Pipelines are one per shading model and pipeline state (blend, cull, depth), made when a level
  loads. Everything is shaded in linear space. Whether new content gets a material file format of
  its own is noted here and decided later; the instance structure must not depend on retail's.
  Result: a README section, `Code/RendVk/Material/` and the shader modules.
- [ ] **M3.3 PBR shading baseline.** The standard surface and foliage models: base colour, normal
  map (the tangent stream retail meshes carry), roughness and metalness, the sun as a directional
  light, ambient from the sky's colours, and occlusion and shadow inputs that the import layer can
  feed from baked data. An exposure and a standard filmic tonemap replace the clamp, so PBR output is
  viewable; M6 settles the look. The sky moves into the same light units so it sits with the scene.
  Checked against a reference (a furnace test and a few known materials), not against retail.
- [ ] **M3.4 Retail import: static meshes.** The import layer for static meshes (decision 1): at
  template load, each retail material (its technique key, textures and alpha mode) becomes a
  native material instance. Base, detail, dirt and crack layers are composited into the standard
  model's inputs, sRGB colour is decoded to linear, roughness is derived from the specular or gloss
  data retail stores, leaves and trunks become the foliage model. The baked lightmap's channels
  become the instance's occlusion and shadow inputs, through its atlas offset. These inputs are
  optional per instance and no material reads the lightmap itself, so M6 can replace the baked
  lighting (README, decisions) without touching materials. The translation is
  tuned by eye on several maps; retail's look is not matched. The retail-shaped parts of the M2
  queue (`queue::Material`'s feature bits, `queue::Lighting` and the retail formulas in
  `mesh.slang`) leave the build.
- [ ] **M3.5 GPU scene.** The persistent scene (decision 2): instances registered once with their
  geometry, material instances per part, bounds, levels of detail and transform, in GPU buffers;
  registered and removed through the hooks M3.1 found; static instances never touched again,
  moving ones update only their transforms each frame. Static meshes move onto it, and their
  per-frame draw walk (`drawVanilla`) leaves the Vulkan build, keeping only what M3.1 found the
  engine reads. A map unload empties the scene; the reload script checks it. Revised by M3.1: an
  instance is registered when its owner is set and its template is loaded (`setOwnerObject`, the
  template's `postLoad`) and removed in the mesh's destructor. Geom, explicit LOD, FOV, first
  person, flags, UV animation and opacity are marked in their setters. The engine's walk
  (`updateVisible`, `draw`) stays, since it runs the engine's visual updates, transform push and
  distance fade. The geometry's `+0x18` becomes a touch: the instance joins the frame's list, and a
  transform set since the last read (`setGeometryTransformation` stores a pointer) is copied into
  the frame's upload. Only touched instances draw. "Static" means data uploaded once, not instances
  left out of the per-frame list; the per-instance "needs a touch" flag stays set for everything
  until M6. The streaming preload scan leaves the Vulkan build. The touched-list size and the
  share of changed matrices per frame are measured here.
- [ ] **M3.6 GPU culling and indirect draws.** A compute pass culls the scene's instances against
  the frustum and picks their level of detail, then writes the draws per pipeline, drawn with
  indirect count draws. The transparent bucket's order (back to front) is solved here: sorted on the
  GPU, or a small CPU list if M3.1 shows it stays small. Statistics of instances, draws and
  triangles come back for the timing file. The cull distances are the pass's own parameters, set to
  reproduce today's in M3; M6 sets the draw distance with the fog (PLAN.md). Revised by M3.1: the
  pass's input is the frame's touched list (M3.5), not the whole scene. The engine's query has
  already applied the distance cull and fade (`setCullFade`), so the pass refines the frustum test
  against the instance's box, picks the LOD (keeping an explicit LOD the engine set) and writes the
  draws. Its own distance parameters wait for M6. The transparent bucket (fading instances and
  blended materials, 2 to 3 draws a frame in the M2.1 census) is a small CPU list, sorted at touch
  time.
- [ ] **M3.7 Occlusion culling.** Two-phase occlusion culling against a depth pyramid: last frame's
  visible instances are drawn first, the pyramid is built from their depth, and the rest are tested
  against it and drawn if visible. It replaces the `ObjectDrawer`'s occluder volumes for drawing
  (other readers get their answer as M3.1 decides). Revised by M3.1: no reader outside drawing
  needs the pass's answer. When the drawer's occluder pass (`m_byte60`) is turned off in the Vulkan
  build, the engine's set grows by the objects retail's occluders hid, so they are also animated.
  The CPU cost is measured. The overgrowth and undergrowth lose their occluder tests
  (`isBoundsOccluded`) until M5 replaces them.
- [ ] **M3.8 Terrain material.** The terrain shading model (decision 3): the colour map, the detail
  layers with their weights, the low-detail texture and the lightmap become native terrain material
  inputs, with each detail layer a standard-surface layer (base colour, normal, roughness) so new
  content can give layers full PBR data. Drawn on the retail patch geometry and CPU culler exactly as
  M2.9 left them; the terrain does not join the GPU scene, since M4 replaces its geometry. The
  material takes only a world position, a normal and the terrain texture coordinates, so M4 can use
  it unchanged. The hemi map is imported where the meshes that read it need it (M3.9).
- [ ] **M3.9 Bundled meshes.** The bundled meshes' load half fills the geometry pool (their index
  buffers too, which stayed D3D9 in M2.6); their materials are imported as in M3.4, with the hemi map
  as an ambient occlusion input where retail reads it; they are registered in the scene with a
  transform per part, as M3.1 found the parts move. Their depth-only queue (`RSMTZOnly`), their
  transparency and the first-person draws go with them. Vehicles and props draw on several maps.
  Revised by M3.1: the parts are `m_partTransforms`, pointers into the child objects' matrices (or
  an animated bundle's bones), changed in place. They are copied at every touch, and a zero matrix
  hides a part. A bundled mesh is first person when its FOV override is set or when it belongs to
  the local player's vehicle in first-person view (`BundledMeshDraw.cpp`). First-person meshes draw
  after the world with the renderer's second view (`+0xD4`), outside occlusion culling.
- [ ] **M3.10 Skinned meshes.** The skinned meshes' load half fills the pool; the engine's bone
  matrices are uploaded each frame into a bone buffer, and the meshes are skinned on the GPU
  (in a compute pass into a per-instance vertex range, or in the vertex shader; decided here).
  Their materials are imported, and they are registered in the scene. Soldiers draw, including in
  first person. Revised by M3.1: the bones are a pointer to the skeleton's matrices
  (`SkinnedMesh::setBoneTransforms`), set by `handleVisualUpdate` for every soldier in the engine's
  set and final before the deferred pass. They are copied at the touch. The per-part palette
  multiply (`updateBonePalettes`) moves to the GPU.
- [ ] **M3.11 Close.** On several maps (chosen in M3.1 to cover clouds, the transparent bucket with
  data, trees through the static-mesh arms and compact terrain, which Dalian Plant does not reach):
  the scripted fly-overs validation-clean with synchronization validation, Release frame times
  against M2.11's with the CPU parts listed, a map reload, the menu over the scene, the D3D9 flavour
  still builds, and the summary written. Revised by M3.1: Dalian Plant, FuShe Pass (clouds, the most
  likely static trees) and Strike at Karkand (a 513 grid, a town). Each fly-over gets a long shallow
  view for the transparent bucket. Compact terrain is checked by M3.8's load log and may not exist in
  vanilla content.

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
   cannot take a frame's delay (decision 2026-11-28).

## Summary

Written when the milestone closes.

## Notes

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
