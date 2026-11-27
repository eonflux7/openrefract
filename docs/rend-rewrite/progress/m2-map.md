# M2: A map renders

Goal and done condition: see [PLAN.md](../PLAN.md).

Status: `[ ]` todo, `[~]` in progress, `[x]` done (commit), `~~struck~~` dropped.

## Tasks

- [ ] **M2.1 World census.** Before porting anything, find out what draws a map. Load Dalian Plant
  single player on the Vulkan flavour with the census on (and the D3D9 flavour for comparison),
  stand and fly over the map, and record every world draw path (owner, technique, calls per frame,
  target), every vertex/index buffer creation and lock, and every texture load with its caller.
  Result: a table of draw paths and a list of the load-side call sites that M2.5, M2.6 and M2.9 move,
  each assigned to a task below. The census extends to buffer creation and texture loads if it does
  not see them yet. Tasks after M2.2 are revised if the census finds paths that are not listed here.
- [ ] **M2.2 Camera path and timing.** A scripted fly-over of Dalian Plant for repeatable runs
  (screenshots, validation, frame times), driven through the input script or a small debug camera
  hook in the Vulkan build, plus manual flying in single player. GPU timestamps per pass, and CPU
  frame time, logged and summarised per run (worst frame, percentiles).
- [ ] **M2.3 Scene frame.** The 3D scene draws into a linear RGBA16F target with a D32F reverse-Z
  depth buffer (decision 5); projection and view come from `IRenderView`, converted to reverse-Z.
  A trivial tonemap writes the scene into the UNORM swapchain, and the menu and HUD draw over it in
  gamma space. The world function in `BF2Render.cpp` (the render-scene path that calls
  `renderQueuesFlushWorldPass`) calls the ported passes in its existing order; unported passes in
  it are logged and skipped.
- [ ] **M2.4 Geometry pools.** A few large GPU buffers (vertices, indices) with sub-allocation,
  uploads through transient staging, freeing on map unload. Shaders read vertices through the
  bindless table (vertex pulling, helpers in `bindless.slang`), so there are no fixed vertex
  layouts in the pipelines (decision 2).
- [ ] **M2.5 Texture loading.** Map textures load straight into `gfx::Texture` with a bindless
  index from our own DDS reader, replacing `TextureManager`'s loading in the Vulkan build; no CPU
  copy is kept (decision 3). Engine code keeps its `EngineTexture` handles. The texture bridge stays
  for what still creates its own D3D9 textures (Swiff, fonts, video). Memory and load time are
  measured against the bridge.
- [ ] **M2.6 Mesh load half.** The buffer creation in `StaticMeshTemplate`/`MeshTemplate` moves into
  an `.inc` (a pure move, objects compared, D3D9 build unchanged); the Vulkan version fills the
  geometry pools and keeps no D3D9 buffers.
- [ ] **M2.7 Material system and queue.** Our own queue and material system (decision 1): the
  technique names mesh files carry map to feature sets, material records live in a bindless
  buffer, the queue sorts by key and draws. `StaticMesh::drawVanilla` keeps its LOD, light
  gathering and culling and fills our queue instead of `RenderQueueEntry`. `RenderQueue` and
  `RaShader` leave the Vulkan build for meshes.
- [ ] **M2.8 Lighting inputs.** Base colour times baked lightmap, one directional sun and a
  hemisphere ambient from `LightManager`'s colours, alpha test (decision 4). One Slang shader for
  static meshes. The light colours the world function writes into the Ra constant table
  (`raShaderConstantsAt`) move into our frame constants.
- [ ] **M2.9 Terrain.** Terrain's buffer creation and draw half move the same way (`Terrain.cpp`,
  `TerrainDraw.cpp`). One shader for the colour map, detail textures and lightmap, not retail's
  passes; the surrounding patches out to the horizon. CPU LOD and culling stay. Water is M3.
- [ ] **M2.10 Sky dome.** `SkyDome`'s draw half: the dome and its clouds, after the opaque pass.
- [ ] **M2.11 Close.** The scripted fly-over validation-clean with synchronization validation; in a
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

## Notes

Newest first. Tag each entry with the task ID.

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
