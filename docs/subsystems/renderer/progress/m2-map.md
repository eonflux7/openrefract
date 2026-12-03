# M2: A map renders

Goal and done condition: see [PLAN.md](../PLAN.md).

Status: `[ ]` todo, `[~]` in progress, `[x]` done (commit), `~~struck~~` dropped.

## Tasks

- [x] **M2.1 World census.** Done: see the notes below. Before porting anything, find out what draws a map. Load Dalian Plant
  single player on the Vulkan flavour with the census on (and the D3D9 flavour for comparison),
  stand and fly over the map, and record every world draw path (owner, technique, calls per frame,
  target), every vertex/index buffer creation and lock, and every texture load with its caller.
  Result: a table of draw paths and a list of the load-side call sites that M2.5, M2.6 and M2.9 move,
  each assigned to a task below. The census extends to buffer creation and texture loads if it does
  not see them yet. Tasks after M2.2 are revised if the census finds paths that are not listed here.
- [x] **M2.2 Camera path and timing.** Done: see the notes below; manual flying was not built (notes). A scripted fly-over of Dalian Plant for repeatable runs
  (screenshots, validation, frame times), driven through the input script or a small debug camera
  hook in the Vulkan build, plus manual flying in single player. GPU timestamps per pass, and CPU
  frame time, logged and summarised per run (worst frame, percentiles).
- [x] **M2.3 Scene frame.** Done: see the notes below. The 3D scene draws into a linear RGBA16F target with a D32F reverse-Z
  depth buffer (decision 5); projection and view come from `IRenderView`, converted to reverse-Z.
  A trivial tonemap writes the scene into the UNORM swapchain, and the menu and HUD draw over it in
  gamma space. The world function in `BF2Render.cpp` (the render-scene path that calls
  `renderQueuesFlushWorldPass`) calls the ported passes in its existing order; unported passes in
  it are logged and skipped. Revised by the census: the skipped passes include the shadow-map
  pass (`LightManager::renderShadowMaps`, about 30 draws a frame; M4), the `RSMTZOnly` queue
  (bundled-mesh depth only; M3) and the queues after the opaque pass (water, transparency, first
  person; M3), and the terrain's screen-size light target goes with retail's terrain passes (M2.9).
- [x] **M2.4 Geometry pools.** Done: see the notes below. A few large GPU buffers (vertices, indices) with sub-allocation,
  uploads through transient staging, freeing on map unload. Shaders read vertices through the
  bindless table (vertex pulling, helpers in `bindless.slang`), so there are no fixed vertex
  layouts in the pipelines (decision 2).
- [x] **M2.5 Texture loading.** Done: see the notes below. Map textures load straight into `gfx::Texture` with a bindless
  index from our own DDS reader, replacing `TextureManager`'s loading in the Vulkan build; no CPU
  copy is kept (decision 3). Engine code keeps its `EngineTexture` handles. The texture bridge stays
  for what still creates its own D3D9 textures (Swiff, fonts, video). Memory and load time are
  measured against the bridge. Revised by the census: every map texture comes through
  `TextureManager::loadTextureFromFile` (from the sweep's `reupload`, `refreshFileSuffix` and
  `getTexture`), and nothing reads one back. The menu's own `TextureManager` textures (the font
  pages, `Renderer::initialize`'s) go the same way, and M1's halves must keep drawing them. Baseline
  in the notes. Revised by the plan check: a file
  load fills a GPU texture held by the `EngineTexture` and leaves its D3D9 texture null, with no
  stand-in texture made to stand for it. Textures made by code (`create2DOrVolumeTexture`,
  `createCubeTexture`: locked and filled by their owners) stay stand-in textures behind the bridge.
  The sweep's residency test (`baseTexture`) becomes an accessor that knows both. Draw halves take
  a texture from the `EngineTexture` through one accessor (its own GPU texture, or the bridge's
  copy for a code-made one); the M1 font half takes its page from `m_texture` that way instead of
  reading the D3D9 texture back from the effect.
- [x] **M2.6 Mesh load half.** Done: see the notes below; bundled and skinned index buffers stay D3D9 until M3 (notes). The buffer creation in `StaticMeshTemplate`/`MeshTemplate` moves into
  an `.inc` (a pure move, objects compared, D3D9 build unchanged); the Vulkan version fills the
  geometry pools and keeps no D3D9 buffers. Revised by the census: the sites are
  `StaticMeshTemplate::buildVertexBuffers` (in `StaticMeshMaterial.cpp`) and
  `MeshTemplate::buildIndexBuffer`, which builds the index buffers of every mesh type (static,
  bundled, skinned); the task decides whether bundled and skinned index buffers move now (their
  draws are skipped until M3) or keep D3D9 buffers. The sky dome's geometry is a
  `StaticMeshTemplate`, so M2.10 draws from these pools.
- [x] **M2.7 Material system and queue.** Done: see the notes below; the tree arms were not reached on Dalian Plant (notes). Our own queue and material system (decision 1): the
  technique names mesh files carry map to feature sets, material records live in a bindless
  buffer, the queue sorts by key and draws. `StaticMesh::drawVanilla` keeps its LOD, light
  gathering and culling and fills our queue instead of `RenderQueueEntry`. `RenderQueue` and
  `RaShader` leave the Vulkan build for meshes. Revised by the census: static meshes include trees
  (`RaShaderLeaf`, `RaShaderTrunkSTMDetail` materials), and a few static meshes are flushed in the
  transparency queue after the sky, so the queue has an alpha-blended bucket. The static-mesh
  feature bits seen: base, detail, ndetail, dirt, crack, parallax detail, lightmap, alpha test,
  shadow, point light. Revised by the plan check: `StaticMeshTemplate::initTechniques` builds a
  `RaShaderSTM.mfx` permutation per material at load, which compiles its effect. In the Vulkan
  build the template keeps its feature bits and builds no `RaShader`, so no static-mesh effect is
  loaded or compiled. Revised by the GPU-scene decision (README): the draw record is keyed by
  geometry (`mesh::Geometry`), material and transform source, for every queued mesh type, not by
  one retail entry per material per frame, so a GPU culling pass can fill the queue later. The
  CPU cost of the static per-frame walk filling it is measured (M2.11 reads it).
- [x] **M2.8 Lighting inputs.** Done: see the notes below; the hemisphere ambient is retail's sky term, not the hemi map, and the near trees are reached only through overgrowth (M3) (notes). Base colour times baked lightmap, one directional sun and a
  hemisphere ambient from `LightManager`'s colours, alpha test (decision 4). One Slang shader for
  static meshes. The light colours the world function writes into the Ra constant table
  (`raShaderConstantsAt`) move into our frame constants. Point lights (the `pointlight`
  permutations and terrain passes 1 and 13) are outside the scope, with shadows (M4). Revised by the
  plan check: the frame constants read the sources (`LightManager`'s colours, the terrain's sun,
  `HemiMapManager`), not the Ra table, and the Vulkan world half stops writing the Ra constants:
  no `RaShader` draws in that build, so nothing reads them. Revised by M2.8: static meshes read
  neither the terrain's sun nor the hemi map in retail, so the frame constants carry the light
  manager's colours and the sky light's direction only; the terrain's sun goes with M2.9 and the
  hemi map with the renderers that read it (M3).
- [x] **M2.9 Terrain.** Done: see the notes below; water, the underwater tint, point lights and dynamic shadows are not drawn (notes). Terrain's buffer creation and draw half move the same way (`Terrain.cpp`,
  `TerrainDraw.cpp`). One shader for the colour map, detail textures and lightmap, not retail's
  passes; the surrounding patches out to the horizon. CPU LOD and culling stay. Water is M3.
  Revised by the census: the buffer sites and retail's passes are listed in the notes; retail
  draws the terrain twice (lighting into a screen-size target, then the colour passes), which one
  pass replaces. No surrounding patch drew on the ground-level walk; M2.2's fly-over checks them.
- [x] **M2.10 Sky dome.** Done: see the notes below; only the no-cloud technique was reached on Dalian Plant (notes). `SkyDome`'s draw half: the dome and its clouds, after the opaque pass.
  Revised by the census: Dalian Plant draws the dome without clouds (`SkyDomeNV3xNoClouds`), so
  the cloud layer is checked on a map that has one (M3). The sun flare (`SkyDomeSunFlare` and its
  occlusion query) moves to M4 with glow.
- [x] **M2.11 Close.** Done: see the notes below; the second load crashed until the road queue was emptied (notes). The scripted fly-over validation-clean with synchronization validation; in a
  Release build with validation off, no frame on the path above 16.7 ms at 1280x800; screenshots
  beside the D3D9 flavour's (to show nothing listed is missing, not for parity); a map unload and
  reload leaves the frame drawing; the menu still draws over the scene; the D3D9 flavour still
  builds; the summary written.

## Decisions

Owner decisions, 2026-11-27 (also in the README's decisions). M2 is built from scratch on the
new layer and does not work around retail structures where the boundary allows it.

1. **New queue and material system (M2.7).** The queued renderers fill our own queue; `RenderQueue`
   and `RaShader` are not used for meshes in the Vulkan build. The geometry renderers' CPU halves
   (LOD, light gathering, culling) stay, as decided in M0; GPU culling and indirect draws would
   change that boundary and are not part of M2.
2. **Geometry loads into GPU pools, no buffer bridge (M2.4, M2.6, M2.9).** The load halves of the
   ported renderers move into `.inc` files and create pooled GPU buffers directly; shaders pull
   vertices through the bindless table. The D3D9 stand-in drops out of the geometry path, and no
   buffer exists twice. Chosen over mirroring stand-in buffers like the texture bridge.
3. **`TextureManager`'s loading is replaced for map content (M2.5).** Settles M1 decision 1's open
   question: map textures load straight into `gfx::Texture`. The texture bridge stays only for
   Swiff, fonts and video, which create their own D3D9 textures.
4. **Shading scope: base colour, lightmap, sun, hemisphere ambient, alpha test (M2.8).** A scope
   cut for a correct first picture, not retail shading. Normal, specular and glow maps, shadows
   and fog are M4.
5. **Scene in linear HDR with reverse-Z (M2.3).** RGBA16F colour, D32F reverse-Z depth, a trivial
   tonemap into the UNORM swapchain, UI on top in gamma space (the frame M1 decision 2 planned).
6. **Unported geometry is logged and skipped.** Bundled and skinned meshes (vehicles, soldiers,
   props), overgrowth, undergrowth, roads, decals, particles and water draw nothing until M3; no
   placeholders.
7. **Camera and performance target (M2.2, M2.11).** A scripted fly-over for repeatable checks plus
   manual flying. "Usable frame rate" means no frame on the path above 16.7 ms (60 fps) at
   1280x800 in a Release build with validation off.

## Summary

M2 is done: Dalian Plant loads and draws through the Vulkan layer with the camera from
`IRenderView`. Terrain out to the surrounding patches, static meshes with their layers, lightmaps,
sun and sky light, and the sky dome are all there. The scripted fly-over and a map reload are
validation-clean with synchronization validation, and in a Release build no frame on the path
comes near the budget: the worst is 2.0 ms against 16.7. Everything else in a map (bundled and
skinned meshes, overgrowth, undergrowth, roads, water, decals, particles) is logged and skipped,
as decision 6 planned.

What was learned and what it changes:

- The porting pattern from M1 held for the 3D halves: a pure move into an `.inc` (D3D9 objects
  compared every time), then a Vulkan `.inc` that keeps the retail body's CPU work and replaces
  only its buffers or draws. Load halves fill the geometry pool directly (decision 2) and no
  buffer exists twice. RSS fell from 1384 MB (M2.1, everything through the bridge) to about
  1000 MB.
- Retail's structure gave way where the boundary allowed it. Static meshes build no `RaShader` and
  compile no effect, the world half writes nothing into the Ra table but the fog, the terrain draws
  in one pass instead of retail's two and its per-layer passes, and the sky sits on the far plane.
  What stays retail is the per-frame CPU walk.
- The per-frame walk is not the bottleneck at M2's scope. With the cap off, a whole frame is
  0.27 ms of CPU at the median and 0.4 ms of GPU at ground level. The static walk is at most
  0.33 ms and the `ObjectDrawer` at most 0.38 ms. So the frame times do not force the GPU scene
  ahead of M4 (README, decisions); M3 adds the bundled and skinned walks, and they are measured
  again there.
- Skipping a pass is not free of consequences. A skipped pass whose renderer is filled during the
  frame still has to be emptied: the Ra queues since M2.3, and from M2.11 the compiled-road queue.
  That queue grew every frame and crashed the first frame after a reload. Each pass M3 ports or
  keeps skipping needs the same check, and the reload script (`tools/rendvk/reload.txt`) is the
  test for it.
- Dalian Plant reaches only part of what was ported: no clouds, no lit sky, no triangle strips,
  no transparent bucket with data, no compact terrain, no tree through the static-mesh arms
  (they come through overgrowth). M3 runs on several maps and has to cover them.
- Not drawn and still visible in the comparison: water, which leaves the sea floor and black
  patches out at sea (M3); fog (M4); vehicles, flags and soldiers (M3); nametags and the HUD
  (M5). The in-game menu draws over the scene, but with its own opaque background, so no
  translucent overlay over the world has been seen yet; the HUD is the first (M5).

## Notes

Newest first. Tag each entry with the task ID.

### 2026-11-27 — M2.11 done

- Synchronization validation (`BF2_REND_VK_VALIDATION=1`, `VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true`,
  `VK_KHRONOS_VALIDATION_SYNCVAL_FULL_VALIDATION=true`; RelWithDebInfo, copied profile state, warm
  effect cache): the fly-over, about 6700 frames on the path, exit 0, no validation messages, all
  ten captures. The reload script (below) on the same settings ran 5995 presents with two map
  loads and quit through the menu: the device was destroyed with 0 errors and 0 warnings.
- Frame times, Release build (`out/build/rend-vk-release`, validation off), 1280x800, RTX 2060,
  the fly-over with `exec game.lockFps 0` and without captures (README, Fly-over and frame timing):
  5510 path frames, interval p50 0.27 ms, p95 0.71, p99 0.99, max 2.01; CPU p50 0.24, max 1.83;
  GPU p50 0.17, max 0.46 (scene pass max 0.42). No frame on the path over 16.7 ms; the slowest
  phases are the ground ones (p50 0.57 to 0.64 ms). CPU parts: static mesh walk p50 0.06, max
  0.33; `ObjectDrawer` p50 0.01, p99 0.23, max 0.38; terrain walk at most 0.07. Frames over 16.7
  ms outside the path are loading (96) and the three map-entry frames of `loaded`. The first
  Release run took about 100 s to load against about 20 s for later runs. That is likely the
  new binary's effect cache filling, but it was not checked.
- Screenshots: [m2/close-flyover.jpg](m2/close-flyover.jpg), each fly-over view with the D3D9
  flavour's on its left (from `flyover-d3d9.jpg`). Every difference is a listed gap: the sea (the
  D3D9 flavour's water; here the sea floor, black where the patches out at sea have no colour
  map), the yellow trees (overgrowth), the tank and the flags (bundled meshes), the nametag
  icons, and the fog over the far terrain. Nothing the M2 tasks port is missing.
- Map unload and reload, `tools/rendvk/reload.txt`: a held view, Escape, DISCONNECT, the
  SINGLEPLAYER page's START (Dalian Plant was selected), the same view, a short flight, Escape,
  QUIT, YES: [m2/reload.jpg](m2/reload.jpg). The first run crashed in the first world frame of
  the second load, in `RoadCompiledRenderer::add` (`ObjectDrawer`'s deferred pass), on a road of
  the first level. The road renderer's queue is emptied only by its own render-path listener,
  which the Vulkan world half skips (M3). So the queue grew every frame (it is also why the
  `ObjectDrawer`'s time rose over a run: its `done` phase p50 fell from 1.31 to 0.62 ms with the
  fix) and kept the unloaded level's roads. The world half now empties it every frame, with or
  without the road switch (`roadCompiledRendererDiscard`, `Geom/RoadCompiledRenderer.cpp`, under
  `BF2_REND_VK`, as retail's disabled-renderer arm does). The other skipped passes were checked
  for the same pattern: undergrowth clears its draw order inside its own render, decals are
  persistent, the particle renderers reset their counters inside `onPathDraw`, and only roads and
  meshes come through the `ObjectDrawer`'s deferred pass. After the fix the run ends cleanly: both
  loads give the same view, the pool stays one block (27 MB of ranges) across the reload, and the
  first load's geometry is given back.
- The same run showed the scene's two targets still alive at device destruction (destroyed by the
  device; harmless). They are now released when the stand-in's device is destroyed
  (`scene::release`, through `rendvk_release_device_objects`, a weak hook beside
  `rendvk_prepare_pipelines`); the next run destroyed the device with nothing left alive.
- The menu over the scene: the in-game menu (Escape) draws after the tonemap through the
  stand-in, on both loads, with its opaque background, and the quit dialog over it.
- The D3D9 flavour (`out/build/rend-d3d9-check`) builds. Its `RoadCompiledRenderer` and
  `BF2Render` objects (in `bf2_renddx9_static` and `bf2_client_objects`) compared before and after:
  code with relocations, symbols, `.rodata`, `.data`, `.bss` and every non-debug section size
  identical.
- Not exercised: a map other than Dalian Plant, a reload into a different map, `admin.runNextMap`
  (the server-side level change), resizing the window with a map loaded, and a reload with
  `GSKeepTemplates`.

### 2026-11-27 — M2.10 done

- Move (pure, D3D9 build unchanged): `SkyDome::onRenderPathNotification` is `Geom/SkyDomeDraw.inc`
  (in `SkyDome.cpp`, in place). D3D9 flavour objects (`SkyDome` in `bf2_renddx9_static` and
  `bf2_client_objects`) compared before and after: code and relocations, symbols, `.rodata`,
  `.data`, `.bss` and every non-debug section size identical. The D3D9 flavour builds.
- Draw (`Code/RendVk/Sky/`): the Vulkan `onRenderPathNotification` (`SkyDomeDraw.inc`) makes the
  D3D9 body's choices and hands them to `sky::draw` (`Sky.{h,cpp}`): the technique as a mode of
  `Shaders/sky.slang` (no clouds, one or two cloud layers, the lit variants, under water), the
  world matrix before the projection (dome rotation, scale and position, then the camera's rotation
  only, `rotMult`), the cloud offsets, lerp factors and fade distances, the lighting blend and colour,
  and the fog colour from the Ra table (written by `postProductionUpdateFog`, which the world half
  still runs). The geometry is the `skydome` template's pool geometry (M2.6: 667 uncompressed
  vertices, 3360 indices), drawn from index 0 with the material's primitive count in the
  template's primitive type, as the D3D9 body draws it. The world half calls the listener and the
  flare's pass 0 (which returns for a mode of 0) in their retail place, after the roads.
- Shader: retail's `SkyDome.fx` formulas (the game loads `mods/bf2/shaders/skydome.fx`, which has
  the lit techniques the expansion pack's copy lacks): the no-cloud technique places the dome with
  w = 10 (`vsSkyDomeNoClouds`); the clouds scroll by their offsets, fade by the object-space distance
  and vanish below the equator; the lit variants add the lighting colour times the sky's alpha
  times the blend; under water draws the fog colour. Element 15 of the dome-to-clip matrix is set
  to 1 as retail sets it in its WorldViewProjection. Gamma content converted to linear.
- Depth, a deliberate change: retail projects the dome with a far plane of 2500
  (`kSkyFarPlane`) and tests it `LESSEQUAL` against the world's depth, writing it. Here the clip z
  is 0, the far plane in reverse-Z: tested `greaterEqual` against the cleared depth, not written,
  both faces drawn. The dome covers exactly the pixels nothing drew, whatever its scale. Not taken
  over: the profiler, the technique selection on the effect and the temporary far plane. Without a
  heightmap cluster the camera counts as above water (the D3D9 body compares against an
  uninitialised water level); a primitive type other than a list or strip is logged and skipped.
- Runs (RelWithDebInfo, validation on, copied profile state, warm effect cache): the fly-over, 6701
  frames, exit 0, no validation messages; the ground walk (`map-census.txt`), 5280 frames, exit 0,
  no validation messages. The sky matches `flyover-d3d9.jpg`: the same clouds in the same places
  over the sea, at the edges and above the plant, the horizon where the D3D9 flavour has it:
  [m2/sky-flyover.jpg](m2/sky-flyover.jpg), same views. Looking straight up (the walk's `sky` view)
  the zenith draws without a seam. The D3D9 flavour's fog over the far terrain and the sea are M4
  and M3. Frame times (game capped at 100 fps): fly-over GPU scene pass p50 0.20, p95 0.54, max
  0.58 ms (M2.9: p50 0.16, max 0.59); ground walk scene pass p50 0.50, max 0.68; frames over
  16.7 ms are the capture frames and loading.
- Not reached: the cloud techniques (Dalian Plant sets `hasCloudLayer 0`; checked on a map with
  clouds in M3), the lit variants (no lighting blend set), under water (the camera never went
  below the sea level: no water is drawn yet), a triangle-strip dome, a map unload. Not drawn: the
  sun flare, passes 1 and 2 with its occlusion query (M4).

### 2026-11-27 — M2.9 done

- Moves (pure, D3D9 build unchanged): `Terrain::update`, `renderWorldPassBegin` and
  `renderWorldPassEnd` are `Geom/TerrainWorldPass.inc` (in `TerrainDraw.cpp`);
  `loadLodTablesAndBaseGrid` is `Geom/TerrainBaseGrid.inc` and `loadSurroundingPatches` to
  `uploadSurroundingIndices` `Geom/TerrainSurroundingGeometry.inc` (in `Terrain.cpp`);
  `QuadPatchDetailLayer` and `QuadPatch` from construction to load are `Geom/QuadPatchLoad.inc` (in
  `QuadPatch.cpp`), and `SurroundingPatch`'s constructor, destructor and load
  `Geom/SurroundingPatchLoad.inc` (in `SurroundingPatch.cpp`). D3D9 flavour objects (`Terrain`,
  `TerrainDraw`, `QuadPatch`, `SurroundingPatch` in `bf2_renddx9_static` and `bf2_client_objects`)
  compared before and after the whole change, with code and relocations, symbols, `.rodata`,
  `.data`, `.bss` and every non-debug section size: identical. The D3D9 flavour builds.
- Load (`Code/RendVk/Terrain/*.inc`): the D3D9 bodies with their buffers replaced; the bytes are the
  ones the D3D9 bodies write, in pool ranges held by `m_gpuGeometry` of `Terrain`, `QuadPatch` and
  `SurroundingPatch` (`Terrain/Terrain.h`) and given back by their destructors. The surrounding
  ring's never-filled third buffer is not made; the detail layers' index buffers are skipped in the
  file (one pass draws every layer through the LOD index buffer, so only retail's per-layer passes
  drew them, about 16 MB on Dalian Plant); the shadow ranges' dynamic index buffer at the end of
  `Terrain::load` is not made (a hook: the gather that fills it is M4's). Dalian Plant: 64 patches,
  24.4 MB of 24-byte single-stream vertices (no compact content, so no base grid), 0.7 MB of LOD
  indices, three surrounding patches (1.1 MB) and the ring grids (0.8 MB). The patch vertex
  declaration is not made. The terrain effect (`Shaders/TerrainShader`, `Terrain::init`) is still
  loaded: `init` looks its parameters up, and leaving it out would take a larger hook; nothing
  draws with it.
- Draw: the Vulkan world half calls `renderWorldPassBegin` and `renderWorldPassEnd` in their
  retail places. `update` runs the culler's step; `updateWaterConstants` (Ra table writes for the
  water shaders) is logged and skipped (M3), so the world half still writes nothing into the Ra
  table but the fog. Begin computes `applyFrameConstants`' CPU values (the camera's height above
  the terrain, which the culler's walk reads the next frame, and the morph limits when the lighting
  is dirty) and draws the whole terrain in one pass (`TerrainWalk.cpp`, `terrain::drawPatches`): per
  patch its visible nodes' LOD ranges, merged as `QuadPatch::draw` merges them, 0.08 to 0.16 ms of
  CPU a frame (`cpu:terrain walk`). End draws the visible surrounding patches
  (`SurroundingPatch::isVisible`) after the world queues. `drawMain`, `drawFinal`,
  `drawSurrounding`, `applyFrameConstants` and the patches' draws stay compiled in `TerrainDraw.cpp`,
  `QuadPatch.cpp` and `SurroundingPatch.cpp`, reached only by the D3D9 arms; they leave with the D3D9
  layer (M5).
- Shader (`Shaders/terrain.slang`), retail's high-quality formulas (`TerrainShader_Shared.fx`,
  `TerrainShader_Hi.fx`): position and geomorph as `geoMorphPosition`, with the morph delta adder
  taken as D3DX lays out a `float3[3]` value (the twelve floats `setMorphConstants` writes, three to
  an element); light `2 * lightmap.g * sun + lightmap.b * GI` from the terrain's own colours
  (`getSunColorRaw`, `getGIColorRaw`, new in the frame constants, now 304 bytes); colour map times
  light times 2 times the low-detail term (the low-detail texture on three planes by the patch's
  component map), and at LOD 0 the detail layers, each weighted by its detail map channel and faded
  to 1 with the geomorph, summed where retail adds one blended pass per layer. Plane-mapped layers
  draw on three planes with their side texture; the low-detail texture's vertical planes use the far
  tiling at every LOD (retail's FullDetail samples one of them at the detail tiling). The ring: colour
  map times 4 times the low-detail term, unlit, as `Shared_PS_STNormal`. Both cull clockwise faces
  as retail's passes do and write depth.
- Runs (RelWithDebInfo, validation on, copied profile state, warm effect cache): the fly-over, 6707
  frames, exit 0, no validation messages; the ground walk (`map-census.txt`), 5467 frames, exit 0, no
  validation messages. The land matches `flyover-d3d9.jpg` closely (lit slopes, baked shadows, the
  detail and low-detail textures, the mountains at the west and south edges):
  [m2/terrain-flyover.jpg](m2/terrain-flyover.jpg), same views. Where the D3D9 flavour shows water,
  this one shows the sea floor: sand, and black for the patches out at sea, which have no detail
  layers and so load no colour map (retail draws them with a null texture too, under its water).
  The surrounding terrain draws at the map edges (the sand band of the east edge view). Frame times
  (game capped at 100 fps): fly-over GPU scene pass p50 0.16, p95 0.53, max 0.59 ms (M2.8: 0.04 to
  0.24 by phase); ground walk GPU frame p50 0.41, max 0.94 ms; frames over 16.7 ms are the capture
  frames and loading.
- Not drawn: water, the water constants and the underwater tint and layer (retail's detail layer 6,
  pass 14) (M3); point lights (passes 1 and 13), dynamic shadows (pass 7) and fog (M4); the
  environment-mapped layers' reflection (drawn as plain layers). Not reached: compact (base grid)
  content, half-float ring vertices, pre-0x18 terrain files, low terrain quality, a map unload.

### 2026-11-27 — M2.8 done

- Sources, read in `Shaders_client.zip` as a content reference: `RaShaderSTM.fx` (vertex-lit path,
  `getDiffuseVertexLighting`), `RaShaderLeaf.fx`, `RaShaderTrunkSTMDetail.fx` (and `RaShaderTrunkSTMBase.fx`,
  which is it without the detail map), `RaCommon.fx` (`CEXP` is the identity from ps 2.0 on). All
  three draw twice the light times the material colour. Static meshes: the sun's
  `saturate(N.L) * StaticSunColor` gated by the lightmap's green channel, the sky term
  `0.65 * StaticSkyColor * (1 - saturate(0.2 * N.L))` scaled by its blue channel, and
  `SinglePointColor` by its red channel; without the lightmap permutation the channels act as 0, 1, 1,
  which the shader uses for draws without a lightmap. Leaves: the tree sun times
  `saturate((N.L + 0.6) / 1.4)` plus the tree ambient, alpha doubled (`mul_x4` of the halved vertex
  colour) and tested at 127. Trunks: the static sun's `saturate(N.L)` plus the static sky colour as
  ambient. For both tree models the arms in `drawVanilla` scale the sun by `m_float25C` squared and
  the ambient by `m_float25C`.
- Frame constants (`frame.slang`, `Scene.cpp`, 272 bytes): the sky light's direction and the light
  manager's static sun, static sky, tree sun, tree ambient and single-point colours, read when the
  scene begins (`scene::readLighting`, new `Scene/SceneLight.cpp`, built into the renderer image so
  `Scene.h` stays free of engine types). The world half no longer writes the Ra constant table: the
  global time, the light colours, the terrain's sun, the road fade, the accumulation map and the
  base hemi map are gone. Kept: `g_waterClock` (the terrain's water reads it; now advanced without
  the Ra table's guard) and `postProductionUpdateFog`, because `NametagManager::calcFog` reads its
  FogRange from the table on the CPU. Static meshes read neither the terrain's sun (the terrain's
  own effect parameter, M2.9) nor the hemi map (bundled and skinned meshes, particles, decals: M3)
  in retail, so neither is in the frame constants; the task's hemisphere ambient is the STM sky term.
- Queue: the draw record is 48 bytes (lightmap texture, its texture-coordinate set, the light
  scale, the atlas offset); the material record's spare word names the lighting model
  (`queue::Lighting`). The static-mesh draw passes the instance's lightmap (`m_dword26C`, used when
  the key has bit 0x1, as `RaShaderSTM` reads it), the offset words +0x270..+0x27C as
  `staticMeshStoreLightMapOffset` stores them, set `m_extraUvCount`, and `m_float25C`. The sun is
  applied in world space (normals through the transform's rotation; colour-packed normals decoded as
  `n * 2 - 1`), so the walk's step 6 (the per-instance object-space sun direction) is left out of
  the Vulkan file; it had no other reader.
- Runs (RelWithDebInfo, validation on, copied profile state, warm effect cache): the fly-over, 6713
  frames, exit 0, no validation messages; the ground walk (`map-census.txt`), 5430 frames, exit 0,
  no validation messages. Static meshes are lit: sunlit and shaded faces, and the baked shadows
  (one cooling tower's on the other, under roof overhangs) match the D3D9 flavour's
  `flyover-d3d9.jpg` closely: [m2/lit-static-meshes.jpg](m2/lit-static-meshes.jpg) (D3D9 left,
  Vulkan right; ground and plant views). Frame times (game capped at 100 fps): fly-over GPU scene
  pass p50 0.04 to 0.24 ms per phase (M2.7: 0.03 to 0.14), static mesh walk p50 0.10, max 0.42;
  frames over 16.7 ms are the capture frames. Ground walk: static mesh walk p50 0.14, max 0.76;
  `ObjectDrawer` p50 2.89, p99 9.94, max 27.9 (M2.7: 1.75, 6.29, 15.9; 48 of 4820 frames over 10 ms),
  the difference lying in the bundled and skinned walks and culling it also times, not the static
  walk; M2.11 watches it.
- The open question from M2.7, where M2.1's `RaShaderTrunkSTMDetail` draws came from: from
  `OverGrowth::render` (`OverGrowthRender.cpp`), which draws the near overgrowth trees as pooled
  `StaticMesh` geometries through `StaticMesh::draw` (+0x18), with their distance fade. The Vulkan
  world half skips that call (M3), and the walk itself returns early for overgrowth-owned instances
  unless `renderer.drawOvergrowth` (0x6A7) is set, so no tree reaches the queue on Dalian Plant.
  `render` also updates and queues the far cells (`LeafOG`, `TrunkOG`) into the Ra queues, so it
  stays skipped until M3 ports the cells; its near trees then come into our queue unchanged. A
  validation run with the call put back (not committed) drew the near birches through the leaf and
  trunk models (`nc_birch_cluster01` and its `_lod`: trunk, trunk with detail, leaf), with the alpha
  test and colour close to the D3D9 flavour's; exit 0, no validation messages.
- Not checked: whether any drawn mesh went without a lightmap (the path for one is the 0, 1, 1
  channels). Not reached: the transparent bucket with data, triangle strips, a map unload. The D3D9
  flavour builds; no file under `Code/BF2/` changed.

### 2026-11-27 — Decision: removing the D3D9 layer

The plan check's open question (the README lists the D3D9 draw layer as replaced, but
`BF2_REND_VK_REPLACED` is empty and no milestone removes it) is settled: the layer leaves the Vulkan
build in a task of its own at the end of M5, once the 2D halves set their own parameters and
nothing draws through it (PLAN.md, M5; README, decisions). Until then M2 to M4 add no new
dependency on it.

### 2026-11-27 — M2.7 done

- Move: `StaticMesh::draw` and `drawVanilla` are now `Geom/StaticMeshDraw.inc`, included in place in
  `StaticMesh.cpp`. D3D9 flavour objects (`StaticMesh`, `StaticMeshTemplate` in `bf2_renddx9_static`
  and `bf2_client_objects`) compared before and after the whole change, with code and relocations,
  symbols, `.rodata`, `.data`, `.bss` and every non-debug section size: identical. The D3D9
  flavour builds.
- Vulkan draw half (`Code/RendVk/Mesh/StaticMeshDraw.inc`): the D3D9 file with the gate testing
  `m_gpuGeometry.indices` in place of `m_vertexStream` and step 7's arms replaced; the walk's CPU
  work is unchanged. The ordinary arm computes the technique key exactly as retail does before its
  `staticMeshFindShaderBits` (quality mask and `materialShaderBits`, or the leaf `0xF0`, trunk `0xF9`
  and `0xFA` keys) and queues the material (`Mesh/StaticMeshQueue.cpp`). The water and road arms
  (M3), the point-light pass (M4) and the expansion pack's dispatcher arm are logged once. The
  lighting values the retail arms write into each entry (sun, tree and sky colours, lightmap,
  wind for leaves) are left to M2.8; nothing reads them in this build.
- Queue (`Code/RendVk/Queue/`): a draw names its geometry (`mesh::Geometry`), a material record
  index and its transform source (a pointer to the world matrix, copied when added), plus index
  range, base vertex, list or strip, opacity and camera distance. Material, geometry and transform
  records are shared by draws that name the same one and are rebuilt every frame from the walk;
  the records and the bucket's draw records go into one transient allocation, read by
  `Shaders/mesh.slang` through the bindless table with the offsets in push constants. Opaque draws
  are sorted by pipeline, material, geometry; transparent ones back to front. Eight pipelines
  (opaque or blended, culled or two-sided, list or strip), made with the scene's. The geometry
  record now carries the decode scales (`positionScale`, `texcoordScale`, set by the Vulkan
  `buildVertexBuffers`); the shader finds attributes by usage and set, so it is the same for every
  mesh type.
- Materials: feature bits from the key, as `RaShaderSTM` draws them: base, detail (also for
  parallax detail), dirt, crack only with a per-pixel feature, alpha test for alpha modes 1 and 2 at
  127, alpha from the textures unless a detail map is drawn without the alpha-test permutation.
  Textures through `texture::of` from the `ShaderMaterial`'s slots 1 to 4; uv sets 0 and
  `m_streamIndexA/B/C + 1`. Layers are multiplied in gamma space as authored, then converted to
  linear. Normal, crack-normal and specular maps are not read (M4).
- Load: static-mesh templates keep their technique bits and build no `RaShader`
  (`StaticMeshTemplate.cpp`: the permutation builder skips `getShader` for the static technique map,
  `staticMeshRegisterTechnique` for the fixed ones). The builder is shared with bundled and skinned
  meshes (`meshBuildTechniqueMasks`), which keep their shaders until M3; the first run nulled theirs
  too and crashed in `BundledMesh::draw`, hence the test of the map. No other caller requests an STM
  permutation or the leaf and trunk techniques by name; `Default` is still built for bundled
  meshes.
- Runs (RelWithDebInfo, validation on, copied profile state, warm effect cache): the fly-over, 6716
  frames, exit 0, no validation messages, twice (once with the census: no `RaShader` draw reaches
  the stand-in); the M2.1 ground walk (`map-census.txt`), 5292 frames, exit 0, no validation
  messages. Static meshes draw with their layers, cull correctly and alpha test (railings, crane
  cables): [m2/static-meshes.jpg](m2/static-meshes.jpg) (plant, ground, overview, inside the
  construction site). Unlit and without terrain or sky, as planned.
- CPU cost of the walk (`cpu:` items, game capped at 100 fps): fly-over, `static mesh walk` (the
  static meshes' `draw` calls) p50 0.07 ms, p99 0.14, max 0.26; the whole `ObjectDrawer` call p50
  0.01, p99 0.92, max 1.62. Ground walk with a soldier: static mesh walk p50 0.11, p99 0.21, max
  0.77; `ObjectDrawer` p50 1.75, p95 4.35, p99 6.29, max 15.9 (culling and the bundled and skinned
  walks, which still fill Ra queues). GPU scene pass 0.03 to 0.14 ms. The static walk is not near
  the 16.7 ms budget; the `ObjectDrawer` maximum is worth watching in M2.11.
- Not reached: no vegetation instance entered the static-mesh draw on either walk (checked with
  temporary logging, removed), although the tree templates load; so the leaf and trunk arms ran on
  no data. M2.1's table lists `RaShaderTrunkSTMDetail` draws in the world queue, which only this
  draw selects; where they came from is open (the census's effect naming, or instances drawn under
  a renderer setting this run did not have). Also not reached: the transparent bucket with data
  (nothing faded out on these paths), triangle strips, a map unload with queued records.

### 2026-11-27 — Decision: the per-frame CPU walk and a GPU scene

Asked after M2.6 whether keeping the retail CPU halves limits the from-scratch renderer. Loading,
the GPU data layout, shaders, lighting, the frame's passes and the queue are ours. The limit is the
per-frame walk (`drawVanilla` and its counterparts: CPU culling, LOD and light gathering per
instance, one entry per material), which rules out GPU culling and indirect draws while it stays.
Recorded as a README decision: a persistent GPU scene is the way out, replacing the per-frame draw
halves and keeping the load halves; M2.7's draw record is shaped so that it can be filled that way
later; the timing is decided when M4 starts, or earlier if M2.11's frame times demand it. M2.7
revised accordingly.

### 2026-11-27 — M2.6 done

- Move: `StaticMeshTemplate::buildVertexBuffers`, `buildIndexBuffer` and the packing helpers before
  them are now `Geom/StaticMeshBuffers.inc`, included in place in `StaticMeshMaterial.cpp`. D3D9
  flavour objects (`bf2_renddx9_static`: `StaticMeshMaterial`, `StaticMeshTemplate`, `BF2Render`)
  compared before and after the whole change, with code and relocations, symbols, `.rodata`,
  `.data`, `.bss` and section sizes: identical. The D3D9 flavour builds.
- Vulkan version (`Code/RendVk/Mesh/StaticMeshBuffers.inc`): the D3D9 file with only its buffers
  replaced; `diff` between the two files shows nothing else. The CPU work stays as it is (the
  declaration's classification, the compression scales, the vegetation normals and copies, the
  packing, the vegetation index copies, the declaration released, the source data freed), so the
  template's CPU fields come out the same. The streams D3D9 creates are laid out one after another
  in one block of memory, packed there and uploaded into one pool range; the indices go into a
  second range, in place of the tail call to `MeshTemplate::buildIndexBuffer`. The bytes are the
  ones the D3D9 body writes. The uv-stream loop is bounded by the template's five streams, which
  the D3D9 loop is not. A template without tangents (D3D9 refuses its zero-byte tangent buffer and
  fills nothing) is logged and gets no geometry; none on Dalian Plant.
- The record (`Mesh/Mesh.h`, `mesh::Geometry`, the template's `m_gpuGeometry`) is the same for every
  mesh type: the two ranges and up to eight streams, each with its offset, stride and elements
  (usage, set, `VertexElement` type, offset). Static meshes fill slots in the D3D9 buffers' order:
  0 base, 1 to 5 the extra uv sets, 6 tangents. Made type-neutral before the commit so bundled and
  skinned meshes fill the same record in M3 rather than a parallel one; M2.7's draw record should
  likewise carry geometry, material and transform source for every queued type.
- Bundled and skinned index buffers stay D3D9 until M3. `MeshTemplate::buildIndexBuffer` is
  unchanged; only the static override stops calling it. Their vertex buffers stay D3D9 until M3
  anyway, and retail code that still runs for them reads `m_indexBuffer`
  (`BundledMeshTemplate`'s material setup, `SkinnedMeshTemplate::finalizeMaterials`), so moving the
  indices alone would gain nothing and leave those readers with null buffers.
- Readers of the static template's D3D9 buffers in the Vulkan build, now null: `drawVanilla`,
  `staticMeshDrawExpansion` and `drawShadowMap` test `m_vertexStream` and return (no Ra entries
  are queued for static meshes now; M2.7 replaces that gate along with the queue fill);
  `releaseDeviceResources`, reached every frame through the streaming scan, preloaded the index
  buffer without a null test, so that one line is left out of the Vulkan build (pool geometry is
  resident); the sun flare (`SkyDome::drawFlare(2)`, sky pass 2 after the nametags, still run in
  M2.3) binds the flare mesh's buffers, so pass 2 is skipped and logged like pass 1 (M4).
  `getMemoryUsage` reports no vertex or index bytes for static templates. Not reached:
  `mergeShadowIndexRanges` (from `drawShadowMap`), the lightmap generator
  (`StaticMeshLightmapGeneration.cpp`, a console tool) and `getTriangleIndices` (no caller).
- Runs (RelWithDebInfo, validation on, copied profile state, warm effect cache): the fly-over, 6755
  frames, no validation messages, exit 0, twice (once with the census). 181 static templates
  loaded: 22.8 MiB of vertices (the census's 23.9 MB of `buildVertexBuffers` buffers) and 2.3 MiB
  of indices, in one pool block, 362 ranges; 179 compressed, 2 uncompressed (`skydome` and
  `flaresprite`, the sky's templates, which M2.10 draws). Census: no `StaticMeshTemplate::buildVertexBuffers`
  buffer (717 in M2.1); `MeshTemplate::buildIndexBuffer` 230 (411 less the 181 static ones). Peak
  RSS 1043 MB against M2.5's 1095 MB.
- Not exercised: the release of the ranges at a map unload (M2.11's reload) and the GPU bytes being
  read by a shader (M2.7 draws them).

### 2026-11-27 — M2.5 done

- Move: `TextureManager::loadTextureFromFile` is now `RendDX9/TextureManagerLoad.inc`, included in
  place; the sweep's two `!tex->baseTexture` tests are `!textureResident(tex)` (inline,
  `Texture.h`). D3D9 flavour objects (`TextureManager`, `Texture`, `SwiffFont`, in
  `bf2_renddx9_static` and `bf2_client_objects`) compared before and after with code and
  relocations, symbols, data sections and section sizes: identical.
- Vulkan load (`Code/RendVk/Texture/TextureManagerLoad.inc`): the D3D9 load's path search,
  file watch, `wantu.dds` fallback and mip skip (`seekPastHeaderAndSkippedMips`, fed from our DDS
  header reader), then each kept level read with the D3D9 load's byte counts and uploaded into a
  `gfx::Texture` (sampled and copy source, the format's swizzle). The 2D levels the D3D9 load leaves
  unread (under the smallest mip side) are uploaded as zeros, as DXVK creates a managed texture.
  The `EngineTexture` gets the created description as `textureAttach` writes it (dims, format,
  type, name, `totalBytes`) and the file information; it holds the texture in `gpuTexture`
  (`Texture.h`, Vulkan build only) and has no D3D9 texture. `textureDtor` and `textureAttach`
  free it. The D3D9-to-GPU format table moved from `D3D9Off.cpp` to `Texture/Formats.h` and is
  shared.
- Draw side: `texture::of(EngineTexture*)` gives the file load's texture or the bridge's copy of a
  code-made one; `draw2d::Draw::gpuTexture` takes it. The font half draws its page from `m_texture`
  that way and no longer reads the texture back from the effect.
- Found while running, beyond the census: (1) the HUD minimap loads
  `Menu/HUD/Texture/Ingame/Minimap/map_CombatArea32.dds` and locks it to read its alpha and draw the
  combat area on the CPU (`MemeTexture::beginShape`, `applyCanvas`), whenever the active combat
  area changes (five times on the fly-over). The census's "nothing reads a map texture back" holds
  for map textures but not for this HUD texture. A lock of a GPU texture now reads the level back
  (`textureLockGpu`: the stand-in's pass ended, a copy into a readback buffer, `finish`) into memory
  that lives until the unlock, which uploads it (`textureUnlockGpu`); no copy is kept between locks.
  (2) Nametag text is copied with `UpdateSurface` out of font pages loaded into the system-memory
  pool (`fonts/bf1942_sys`, `menu/nametag/ranks`, `ranks_Woodland`): D3D9 makes those CPU
  textures. A load into that pool runs the D3D9 load (kept as `loadTextureFromFileD3D9`, the
  RendDX9 `.inc` included a second time under that name) and stays a stand-in texture, logged once
  per name.
- Runs (RelWithDebInfo, validation on, copied profile state, warm effect cache): the fly-over,
  6753 frames, no validation messages, no file skipped; the menu walk, 16420 frames, text on every
  screen (main menu and loaded-map captures checked). Same fly-over on the previous commit's build
  for comparison: peak RSS 1377 MB before, 1095 MB now; the level sweep's pass 2 (638 textures)
  1.57 s before, 1.48 s now; renderer level start to the sweep's end 9.87 s against 9.77 s (other
  loading dominates). 713 textures, 290.8 MB went to the GPU directly. The D3D9 flavour builds.
- Not exercised: texture release at a map unload and at device destruction (M2.11's reload and a
  quit through the menu), non-DDS files (none in these runs: every load logged was DDS), cube and
  volume loads drawn (they load; nothing draws them yet).

### 2026-11-27 — Plan check: retail structures

The plan and the code so far, checked against the milestone's rule that M2 does not work around
retail structures where the boundary allows it. Shared code: the M2 changes under `Code/BF2/` are
the pure move of the world half (objects compared), the `renderQueuesDiscard` hook and the `[TEMP]`
input-script camera; nothing retail-faithful changed behaviour. Found, and folded into the tasks
above:

- The Vulkan world half (M2.3) writes the Ra constant table as the D3D9 half does, but no
  `RaShader` draws in that build, so nothing reads it. M2.8 now reads the sources directly and
  drops those writes. The Ra queues the `ObjectDrawer` fills and `renderQueuesDiscard` empties stay
  until their renderers fill our queue (static meshes M2.7, the rest M3).
- M2.5 said the menu's `TextureManager` textures would be loaded directly and still drawn through
  the bridge. The bridge needs a stand-in texture, which a direct load has none of; making one to
  stand for each GPU texture would be the workaround. The font half takes its page from the
  `EngineTexture` instead. Also, the sweep treats a texture without a D3D9 texture as not loaded and
  would reload it at every sweep. Both are now in M2.5. The README's decision said fonts make
  their own D3D9 textures: the font pages come from `TextureManager` (only Swiff and the high-DPI
  glyph pages in `SwiffFont.cpp` make their own).
- M2.7 did not say that static-mesh templates build `RaShader` permutations, and compile their
  effects, at load. Now it does.
- Open, for the owner: the README lists `DiceEffect`, `Effect`, `FXParameter`, `ShaderManager`,
  `Ra/`, `StateManager`, `RenderQueues`, `PostProductionFrameWork`, `BufferManager`,
  `TextureManager` and D3DX as replaced, but `BF2_REND_VK_REPLACED` is empty: all of them are
  still built and run in the Vulkan flavour. M1's 2D halves run the retail effects to read their
  parameters back, so they cannot leave before those halves set their own parameters. M2 takes
  static meshes, terrain and the sky off them; no milestone yet takes them out of the build.

### 2026-11-27 — M2.4 done

- Pool (`Gfx/Pool.cpp`, in the graphics layer, `Device::allocate`, `free`, `upload(PoolRange, ...)`,
  `poolStats`): 64 MB gpu buffers, each a storage buffer in the bindless table and usable as index
  (and vertex) data, so one range can hold either. Ranges are cut best-fit at 16-byte granularity
  (alignment up to 256) and merged with their free neighbours when they come back. A range over a
  block's size gets a block of its own; 128 MB is the most one range can be (the storage-buffer
  range every GPU offers, so the table entry reaches every byte). The pool lives in the layer
  rather than the renderer image because a freed range must wait for the GPU like a destroyed
  buffer: `free` puts it on the device's garbage list (`Garbage::poolBlock`), and its bytes are
  reused only once the timeline passes every submission recorded before the free, including the
  frame being recorded.
- Freeing on map unload: geometry belongs to its owner (template, terrain), which frees its ranges
  when the engine destroys it. For mesh templates that is `GeometryTemplateManager::loadUsedTemplates`
  at the next level load, which erases the templates the new level does not use (unless
  `GSKeepTemplates`), as the D3D9 buffers go today. A block that becomes empty is destroyed unless it
  is the pool's only empty default-size block, which is kept for the next map, so the pool shrinks
  back to one block when a map's geometry goes. No renderer hook is needed for that; M2.6 logs the
  pool's state after a level's geometry loads.
- Uploads go through the device's existing staging chunks (`Device::upload`), submitted before the
  next frame; nothing new was needed there.
- Vertex pulling (`Shaders/bindless.slang`): `VertexStream` (buffer index, byte offset, stride),
  `vertexAddress`, `loadFloat1` to `loadFloat4`, and `loadElement(buffer, address, type)`, which
  decodes every D3D9 declaration type the mesh files store (`VertexElement` in `Gfx/Resources.h`,
  the same values) to a float4 with D3D9's defaults for missing components. Halves are unpacked
  from 32-bit words (`unpackHalf2x16ToFloat`, GLSL.std.450 `UnpackHalf2x16`): Slang's `f16tof32`
  lowers through 16-bit types and would need `shaderFloat16` and `shaderInt16`.
- Vertex index: Slang lowers `SV_VertexID` to `VertexIndex - BaseVertex` (checked in the SPIR-V),
  so it leaves out `drawIndexed`'s vertex offset; `SV_VulkanVertexID` is `VertexIndex` and includes
  it. Pulling shaders use `SV_VulkanVertexID` so that D3D9's base vertex maps to the vertex offset.
- Check (`Gfx/Check.cpp`, `checkPool`, at device creation after the swizzle check): alignment and
  disjoint ranges, the three freed ranges merging back so a whole block fits at offset 0, a 65 MB
  range in a block of its own that is released when freed, ranges freed while a frame is recorded
  held until it has run; then 18 quads, one per element type, pulled from a range at a non-zero
  offset with a 28-byte stride, drawn with `drawIndexed` from index 3 with a vertex offset of 4 per
  quad into an RGBA32F target and read back against the expected values. Passes on the RTX 2060.
  The check leaves one empty 64 MB block, the pool's spare.
- Runs (RelWithDebInfo, validation on, copied profile state): the fly-over (6755 frames) without
  validation messages; a menu run that quits through Quit (`click 1082 17`) and the confirmation
  this profile asks for (YES, `click 692 406` at 1280x800) destroys the device with the
  pool's one block, nothing left alive, 0 validation errors and 0 warnings. No frame-path code
  changed, so no timing run. The D3D9 flavour does not build the graphics layer and no file under
  `Code/BF2/` changed.
- Not exercised: ranges still allocated at device destruction (logged, then destroyed with their
  blocks), and the pool under real load, which starts with M2.6.

### 2026-11-27 — M2.3 done

- Move: the world half of `Renderer::renderFrame`, from `prepareLightFrame` to the last
  first-person queue, is now `RendDX9/BF2RenderWorld.inc`, included in place inside the function.
  Checked on the D3D9 flavour's object (`bf2_renddx9_static`, `BF2Render.cpp.o`): `.text` with
  relocations, symbols, `.rodata`, `.data` and `.bss` identical before and after (only the debug
  information differs). The D3D9 flavour (`out/build/rend-d3d9-check`) builds.
- Vulkan world half, `Code/RendVk/Scene/BF2RenderWorld.inc`: the D3D9 half's order and CPU work
  (light frame, post-production mode selector, particle frame begin, the `ObjectDrawer`'s queue
  fill, the Ra constants: light colours, sun, road fade, fog, accumulation and hemi maps), the
  scene opened before the first pass and tonemapped after the last. Every unported pass is logged
  once and not called (`scene::skip`, with its task): shadow maps (M4), `RSMTZOnly` (M3), terrain
  `renderWorldPassBegin`/`End` (M2.9), overgrowth, undergrowth, roads, decals, particles, water,
  transparency, additive, fog and first-person queues, weather and rain (M3), the world queues
  (M2.7), the sky dome pass 0 (M2.10), its pass 1 and post-production (M4). The Ra queues the
  `ObjectDrawer` filled are emptied without drawing (`renderQueuesDiscard`: the 32 slots, both
  world collections and the default shader's queue, through `flushWithArg(0)`). If the scene
  cannot open (no device, the window has no area), the D3D9 frame clear runs instead. Passes after
  the world half (sky pass 2, nametags, HUD, overlays, console) are unchanged and still reach the
  stand-in.
- Scene (`Scene/Scene.{h,cpp}`): RGBA16F colour and D32F depth, both `colorTarget`/`depthTarget`
  at the swapchain's size (remade on resize), cleared to a dark blue-grey (linear 0.10, 0.13, 0.18,
  until the sky dome) and to depth 0. Reverse-Z: the render view's perspective is rebuilt with
  depth = -n / (F - n) + n F / ((F - n) z), F being near plus `getFarPlane` (the render view keeps
  the far distance measured from the near plane); an orthographic projection gets depth 1 - depth.
  Frame constants (`Shaders/frame.slang`: view-projection with y flipped into Vulkan's clip space,
  world-to-view, camera position, near and far, target size) go into the frame's transient memory
  and are read through the bindless buffer table, with the index and offset in a pass's push
  constants (`scene::frame()`). The tonemap (`Shaders/scene.slang`) is a full-screen triangle into
  the swapchain (`discard` load): clamp to 0..1 and sRGB encoding. Then a D3D9 `Clear` of depth
  and stencil opens the stand-in's back-buffer pass for the overlays (`bridge::endPass` lets the
  scene close the stand-in's open pass first).
- Check: on its first frame the scene compares its projection with the render view's for points
  from the near to the far plane in view space. Dalian Plant: near 0.041, far 610, x/y identical,
  depth within 2.1e-8 of 1 minus the original. (An earlier version compared world-space
  view-projections in floats: with the camera hundreds of metres from the origin and a 4 cm near
  plane, rounding alone moves depth by 4e-4 near the camera, in both flavours alike.)
- `BF2_REND_VK_SCENE_GRID=<y>` draws a debug grid on the plane y (10 m and 100 m lines, x axis
  red, z axis blue, out to the far distance): the fly-over with the grid at y 100,
  [m2/scene-grid.jpg](m2/scene-grid.jpg), follows the scripted views (the edge views at 300 to
  450 m see little of it; ground and ground-turned are the same view, as in the D3D9 run).
- Validation: the full-screen and grid shaders use `SV_VertexID`, which Slang lowers with the
  `DrawParameters` capability; the device now requires `shaderDrawParameters` (Vulkan 1.1 core).
  After that the fly-over runs without validation messages.
- Timing, fly-over without captures, `game.lockFps 0`, RelWithDebInfo, validation on, RTX 2060,
  1280x800: 5540 path frames, interval median 0.59 ms, p95 1.21, p99 1.47, max 2.68; GPU 0.07 ms
  (scene clear 0.01, tonemap 0.03, the overlay pass 0.01). With every world pass skipped this is
  the engine's CPU side alone.
- Occlusion queries (open since M2.1): the stand-in answers every occlusion query with zero
  pixels at once. Two readers act on the answer: `TerrainCuller::filterOccluded` (`QuadPatch.cpp`),
  called only from the terrain's depth-complexity debug draw (`RPDirectX9DepthComplexity`), and the
  sky dome's sun flare (`SkyDome.cpp`), skipped until M4. The frame's event queries (the render-ahead
  fence ring) answer at once and never block. Nothing on the normal frame path changes.
- Not shown: anything drawn over the scene in game. Every overlay after the world half - nametags,
  the HUD and spawn screen (`QuadDrawer`), the frame-time overlay (`renderer.drawFps`) and the
  console - still ends in the stand-in's skipped `DrawPrimitive` (M5), and the in-game menu has its
  own opaque background. The menu over a drawn scene is checked in M2.11.

### 2026-11-27 — M2.2 done

- Camera: the input script's `camera`, `fly`, `camera-fov` and `camera-off`
  (`Platform/InputScript`, [docs/macos-c-input-script.md](../../../heritage/macos-c-input-script.md)), applied
  in `BF2Render::render` (`Game/Main/BF2Render.cpp`) through `IRenderView::setViewMatrix` after
  the player's or demo's view. It lives in the engine, in the `[TEMP]` script tool, not as a
  `BF2_REND_VK` hook in the renderer, because M2.11 needs both flavours on the same path. The
  matrix drives culling as well as drawing: the render view rebuilds its frustum lazily from it
  (`getFrustumPtr`, dirtied by `setViewMatrix`), `getRenderViewDup` is the same object, the
  streaming scan, `QuadPatch`, `SurroundingPatch` and `TerrainDraw` read the same view, and
  `renderFrame` copies it into the Ra camera constants. `fly` moves one step per script pump, so
  the views fall in the same frames on every run and flavour. `exec LINE` runs a console line
  directly (here `renderer.drawHud 0`); the script's `console` command types into the console and
  fails on Linux (`no key produces U+0072`). `phase NAME` names the frames for timing and census.
- Path: `tools/rendvk/flyover.txt`, from the spawn screen (no soldier, so no first-person model or
  random spawn point) with the HUD off: a pass over the plant, out to sea, back towards the plant,
  an overview, the four map edges looking out, down to the power plant, a still view and a full
  turn; ten held views with captures, about 5500 frames. D3D9 flavour:
  [m2/flyover-d3d9.jpg](m2/flyover-d3d9.jpg). Nametag and flag icons still draw with the HUD off
  (`NameTagRenderer`, M5).
- Timing: `BF2_REND_VK_TIMING=<file>` (`Gfx/Timing.{h,cpp}`): timestamp queries around each
  command buffer and each pass (pool per frame slot, read when the slot is reused), CPU interval
  and the time blocked in the device (slot wait, acquire, present, `finish`), the script's phase as
  the label (`openbf2InputScriptPhase`). `tools/rendvk/frametimes.py` summarises per phase and run.
- First run, Vulkan flavour, validation on, RelWithDebInfo, RTX 2060, 1280x800: the game holds
  itself to 100 fps, so the interval is 10.0 ms at the median, 10.5 at p95 and 10.9 at p99 over
  the 5540 path frames; GPU time 0.07 to 0.12 ms (only clears and the light target's pass run; the
  world is skipped). The 15 frames near 95 ms are the captures (PNG readback and encoding in the
  frame of the capture), not the renderer; a timing run without captures leaves the `capture`
  lines out. Real numbers start with M2.3; M2.11's frame-time check needs the cap off (`exec game.lockFps 0`; `BF2Engine::lockFPS` starts at 100).
- Fly-over census (same run, `census.py --log`): the surrounding terrain draws,
  `Terrain::drawSurrounding` with `Shared_SurroundingTerrain`, one draw a frame in 2245 frames, in
  the sea, edge and descend phases; never over the plant or at ground level, which is why the M2.1
  walk saw none. Nothing outside the plan's list was reached (no first-person queues: no soldier).
- Not built: manual flying. A free camera would need the local player's input routed to it in
  shared engine code (the demo spectator camera is driven through `PlayerInput` during demo
  playback only). Left for when a task needs it; the script camera covers the repeatable checks.

### 2026-11-27 — M2.1 done

What draws Dalian Plant, and where its buffers and textures come from, from a census of the
Vulkan flavour.

- Census, extended (`D3D9Off/Census.{h,cpp}`, `D3D9Off.cpp`): the stand-in now also records
  `CreateTexture`, `CreateCubeTexture`, `CreateVolumeTexture`, `CreateVertexBuffer`,
  `CreateIndexBuffer` and every `Lock`, `LockRect` and `LockBox`, with the resource's kind, format,
  pool, usage and lock flags as the target, and the bytes created or locked per path. Stacks are
  18 frames deep, enough to reach the content owner through the texture manager and D3DX.
  `tools/rendvk/census.py` gained a bytes column, `--methods` (filter), `--skip` (more
  pass-through files, to name a load's owner), `--effects` (names each effect from the effect
  cache's request files: the `#line` file, the generated Ra shader's name, or for the few Ra files
  without either, matched by hand against `Shaders_client.zip`), and splits queued draws by the
  `renderFrame` line that flushed their queue. A discard lock counts the whole buffer, so the bytes
  of dynamic locks are an upper bound.
- Walk: `tools/rendvk/map-census.txt`, `--skip-intros --singleplayer-map Dalian_plant` (without
  `--skip-intros` the map does not load), 1280x800, copied profile state, warm effect cache. Loaded
  screen, JOIN GAME, the spawn screen (the world draws behind it), a Special Forces soldier at
  Construction Site, out of the building, five seconds still, a full turn in eight steps, sky,
  ground, a six-second sprint, `quit`. 7244 presents, 1038 paths. The same script on the D3D9
  flavour gave the captures in [m2/census-walk.jpg](m2/census-walk.jpg) (the Vulkan flavour's
  in-game frames are black: every in-game path is skipped). Not covered: flying, vehicles,
  another map. The "ground" view ended near level (mouse acceleration) and `quit` came before the
  run's capture, so the script now waits a second before quitting.

Draw paths per frame, summed per owner, in three phases (still: 500 frames, turn: 1125, run: 675;
run looks mostly at the ground and a wall). Queue rows are `RaShader::draw` from the
`renderFrame` line named; the effect name tells the geometry type (`rashaderstm*` static mesh,
`bm` bundled, `sm` skinned).

| Owner | Technique (effect) | Target | Still | Turn | Run | Task |
| --- | --- | --- | ---: | ---: | ---: | --- |
| `LightManager::renderShadowMaps`: `StaticMesh`, `BundledMesh`, `SkinnedMesh::drawShadowMap` | `DrawShadowMap` | 1024x1024 R16F shadow map | 29.9 | 45.9 | 4.7 | M4 (skipped, M2.3) |
| Queue `RSMTZOnly` (`BF2Render.cpp:2610`) | `RaShaderBMZOnly` | back buffer | 1 | 1 | 1 | M3 |
| `Terrain::drawMain`: `QuadPatch::draw`, `drawGatheredNodes`, `drawShadow` | `Hi_Terrain` p0 ZFillLightmap, p1 and p13 point lights, p7 shadows | 1280x800 A8R8G8B8 light target | 96 | 82 | 54 | M2.9 (replaced) |
| Overgrowth, then the world queue (`renderQueuesFlushWorldPass`, `:2670`): static meshes | `rashaderstm*` (13 permutations) | back buffer | 99 | 90 | 12 | M2.7, M2.8 |
| World queue: trees | `RaShaderLeaf` (with `OVERGROWTH`), `RaShaderTrunkOG`, `RaShaderTrunkSTMDetail` | back buffer | 17 | 16 | 5 | M2.7 (static-mesh trees); M3 (overgrowth) |
| World queue: bundled meshes | `rashaderbm*` (35 permutations) | back buffer | 8 | 11 | 0 | M3 |
| World queue: skinned meshes | `rashadersm*` | back buffer | 10 | 9 | 0 | M3 |
| `UndergrowthSystem::render` | `Undergrowth.fx` `t0_l0`-`l4`, `_ds` | back buffer | 13 | 13 | 7 | M3 |
| `Terrain::drawFinal`: `QuadPatch::drawFinal` | `Hi_Terrain` p3 LowDiffuse, p4 FullDetail, p5 FullDetailMounten, p14 underWater | back buffer | 101 | 87 | 66 | M2.9 |
| `roadQueuePass` (`:2227`), `RoadCompiled::draw`, `RoadCompiledRenderer::drawAll` | `RaShaderRoad`, `roadcompiledFull` | back buffer | 6 | 7 | 6 | M3 |
| `SkyDome::onRenderPathNotification` | `SkyDomeNV3xNoClouds` | back buffer | 1 | 1 | 1 | M2.10 |
| Queue `RSMTWater` (`:2753`) | `RaShaderWaterBase` (3) | back buffer | 8 | 8 | 4 | M3 |
| Queue transparency (`:2758`) | static meshes, trees, bundled, skinned | back buffer | 2 | 3 | 0 | M2.7 (static), M3 |
| Queues first person (`:2796`, `:2806`) | `rashadersm*`, `rashaderbm*` | back buffer | 4 | 4 | 4 | M3 |
| Particles (`psmDrawSortedParticles`, `psmDrawAdditiveParticles`, trails, `MeshParticleMesh`) | `Particles.fx`, `Trail.fx`, `MeshParticleMesh.fx` | back buffer | 1 | 4 | 1 | M3 |
| `DecalRenderer::drawBatch` | `Decals.fx` | back buffer | 0 | 0 | 0 | M3 (14 frames in all) |
| `SkyDome::submitFlarePass` | `SkyDomeSunFlare`, `SkyDomeFlareOcclude`, `...OccludeCheck` | back buffer | 2 | 2 | 2 | M4 |
| `NameTagRenderer::drawNames`, `drawIcons`, `drawArmorBarsAndVehicleIcons` | `Nametag.fx` | back buffer | 8 | 8 | 5 | M5 |
| `QuadDrawer::flush` (HUD) | `PortedMenuShader` `QuadWithTexture` | back buffer | 19 | 22 | 24 | M5 |

About 430 draws a frame standing still. Also per frame: two clears and the render-target
changes of `renderFrame` (back buffer and its 1280x800 D24S8 depth), the shadow map's 2.7 target
changes and clears (R16F colour, D16 depth), `Terrain::drawMain`'s light-target change and clear, and the
dynamic-buffer locks below. No glow, post-production, fog pass (`RSMTFogPass`), lens flare
or delta-transparency draw was reached, and no `StretchRect` after the start-up probe. The
stand-in answers occlusion queries with zero pixels (15531 issued in the run, through
`QueryManager` and the flare check in `SkyDome.cpp`); the census does not record queries, so which
paths act on the zero answers is checked in M2.3.

Load side: the call sites that create the world's buffers and textures, by content owner (the
first frame outside `BufferManager`, `TextureManager`, `Texture.cpp`, D3DX and
`RaStreamDataEditable`). All are managed-pool, write-only, filled once by a lock, unless noted.

| Site | Creates | Count | MB | Task |
| --- | --- | ---: | ---: | --- |
| `TextureManager::loadTextureFromFile` from `sweepPass2` → `reupload` (in `ResourceManager::postLoadLevel`'s `textureManagerSweep`) | map textures: DXT1, DXT5, DXT3, R5G6B5, A8R8G8B8, a volume, two cubes | 638 | 280 | M2.5 |
| `TextureManager::loadTextureFromFile` from `refreshFileSuffix` (`postLoadLevel`, `GSManagedTextures`) | map textures | about 10 | 14 | M2.5 |
| `TextureManager::loadTextureFromFile` from `getTexture` (start-up and menu: fonts, `common/textures/*`, `Renderer::initialize`) | textures | 53 | 10 | M2.5 (keep drawing through M1's halves) |
| `textureAtlasLoadTAI` | two atlas pages (start-up) | 2 | 8 | M2.5 |
| `StaticMeshTemplate::buildVertexBuffers` (`StaticMeshMaterial.cpp`) | vertex buffers | 717 | 23.9 | M2.6 |
| `MeshTemplate::buildIndexBuffer` | index buffers of all mesh types | 411 | 6.2 | M2.6 |
| `MeshTemplate::buildVertexBuffers` | vertex buffers (the types without their own: skinned, to be checked) | 36 | 5.2 | M3 |
| `BundledMeshTemplate::buildVertexBuffers` | vertex buffers | 194 | 20.1 | M3 |
| `QuadPatch::load` | terrain patch vertex buffers | 64 | 25.6 | M2.9 |
| `QuadPatchDetailLayer::load` | terrain detail-layer index buffers | 197 | 16.1 | M2.9 |
| `Terrain::loadLodTablesAndBaseGrid` | base grid index buffer | 1 | 0.8 | M2.9 |
| `Terrain::load` (dynamic, default pool), refilled by `Terrain::lockDynamicIndexBuffer` once a frame with `DISCARD` | index buffer | 1 | 0.1 | M2.9 |
| `SurroundingPatch::load`; `Terrain::buildSurroundingGeometry`, `uploadSurroundingVertices`, `uploadSurroundingIndices` | surrounding ring buffers | 6; 3 + 2 | 1.1; 1.2 | M2.9 |
| `Terrain::drawWaterCell` (at first draw) | water cell buffers | 2 | 0.1 | M3 |
| `OverGrowthCellMesh` (`RaStreamDataEditable`), relocked by `OverGrowth::buildCell`, `updateCell`, `OverGrowthCell::lock` while playing | cell buffers | 200 + 200 | 23.5 | M3 |
| `UndergrowthSystem::load`, relocked by `UndergrowthSystem::buildPatch` while playing | patch buffers | 53 + 53 | 4.1 | M3 |
| `RoadCompiled::loadMesh` | road buffers | 17 + 17 | 2.0 | M3 |
| `ParticleSystemManager`, `DecalRenderer`, `QuadDrawer`, `FontRenderer` | dynamic vertex buffers, refilled every frame (`DISCARD`/`NOOVERWRITE`) | few | - | M3, M5 |
| `XpLightManager` (`createSmallLightTextures`, `fillNormalCubeMip`, `fillPowerLut`, `createShadowResourcesBody`) | lookup textures, shadow map | 15 | 15 | stay on the bridge; shadows M4 |

- No map texture or mesh buffer is read back: the only read-only locks are Swiff's and the fonts'
  own textures (D3DX filtering), the light manager's start-up textures, the M1 font half's vertex
  readback and the frame captures. Decision 3 (no CPU copy) holds.
- Baseline for M2.5, this run: the Vulkan flavour (bridge: each texture and buffer on the CPU, plus
  a GPU copy of each texture) peaked at 1384 MB RSS against 2120 MB for the D3D9 flavour (DXVK);
  from the level's renderer start to the end of the texture sweep took 6.9 s against 5.7 s. Both
  with a warm effect cache.
- Changes to the tasks (marked "Revised by the census" above): M2.3 names the passes it skips, M2.5
  its sites and the menu textures it must keep drawing, M2.6 the shared index-buffer site and the
  sky dome, M2.7 trees and the transparent bucket, M2.8 point lights out of scope, M2.9 its sites and
  the two-pass terrain, M2.10 no clouds on Dalian Plant and the flare to M4. No path outside the
  plan's list turned up; nothing was added.

### 2026-11-27 — M2 plan

Starting points, from reading the source (nothing run yet; M2.1 checks it):

- The world frame is one function in `RendDX9/BF2Render.cpp` (around line 5350). In order: shadow
  maps (`LightManager::renderShadowMaps`), overgrowth, `ObjectDrawer` (fills the queues),
  undergrowth, terrain, `roadScenePass`, light colours into the Ra constants,
  `renderQueuesFlushWorldPass`, sky dome pass 0, scene glow, then the water, transparency, delta
  transparency, additive and first-person queues, particles, sky dome passes 1 and 2, and
  post-production.
- Static meshes are queued: `RenderQueueEntry` (`RendDX9/Ra/RaShader.h`) carries the material, the
  lighting blocks and a `RaShader*`; playback ends in `RaShader.cpp` `DrawIndexedPrimitive`.
- Terrain (`Geom/TerrainDraw.cpp`: `drawMain`, `drawDetailPass`, `drawFinal`, `drawSurrounding`,
  `drawWater`) and `SkyDome` draw immediately through `rendererDrawIndexedPrimitive`.
- Vertex and index buffers exist only as CPU copies in the D3D9 stand-in; nothing uploads them yet.
- Still to find out: whether anything outside the queued meshes reads the Ra constant table once
  `RaShader` is gone, and which immediate paths in the world function need log-and-skip lines.
