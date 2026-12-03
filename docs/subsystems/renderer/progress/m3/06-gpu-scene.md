# M3.6 GPU scene

Status: see the [index](../m3-native-base.md).

## Scope

The persistent native scene (decision 2).

- Instances are registered once with their geometry, material instances per part, bounds, levels
  of detail and transform, in GPU buffers.
- Static data (geometry, materials, bounds, a transform that does not change) is uploaded once.
  Each frame only the adapter's update travels: the live list and the changed matrices.
- The scene's API names no retail concept. Registration, removal and changes come from the adapter
  (M3.7).
- Static meshes move onto it, and their per-frame draw walk (`drawVanilla`) and the streaming
  preload scan leave the Vulkan build.
- The counters come first: live instances and changed matrices per frame, per mesh type, on a
  populated map with bots and vehicles.

Invariants:

- Matrices are copied during the frame's update, never read later through the pointers retail
  keeps (the frame interpolator restores the real transforms in `postRender`).
- Each instance keeps its previous transform (motion vectors, M6).
- Every instance needs an update to draw in M3, because hiding happens on object flags that only
  the engine's walk sees (the object cache, a destroyed object's `OFIsVisible`; M3.2 notes). M6
  decides how statics leave the per-frame list.
- A map unload empties the scene: the reload script requires exactly zero instances, cached
  objects included.

## Done when

Static meshes draw from the scene, `drawVanilla` and the preload scan are out of the Vulkan build,
the counters report on a populated map, and a map unload leaves zero instances.

## Notes

### 2026-11-29 — done

The scene is in (README, GPU scene): `Code/RendVk/GpuScene/` replaces M2.7's queue
(`Code/RendVk/Queue/` is gone), `Shaders/meshscene.slang` reads its records, and static meshes are
touched into it by the Vulkan `StaticMesh::draw` (`Mesh/StaticMeshDraw.inc`,
`Mesh/StaticMeshScene.cpp`). `drawVanilla` and the streaming preload scan (`streamTouchGeometry`
and its frustum query, `BF2Render.cpp`) are not in the Vulkan build; the terrain's own stream tick
stays.

Choices made here, each within the scope:
- **Registration at the first touch**, not at `setOwnerObject` and the template's `postLoad`: the
  template becomes a scene mesh when its materials are imported, and a StaticMesh becomes an
  instance the first time the walk reaches it, so no hook is needed in those setters. Removal is in
  `~StaticMesh`, and removing a mesh removes its instances. M3.7 keeps this unless M6's untouched
  statics need registration without a walk.
- **Changes by comparison.** The retail layer hands over its current values on every touch; the
  scene compares each with what it holds (the matrix's three columns, the variant, the opacity, the
  baked inputs, including the lightmap's texture handle, which changes when a texture is replaced),
  so no setter hook is needed either.
- **One table per record type** (meshes 208 bytes, parts 32, instances 160), each with a CPU copy;
  changed rows are uploaded in runs before the frame's first draw. Uploads already wait for the
  frames in flight (the layer's upload barrier), so records are written in place.
- **The draw index is the first instance** (`SV_VulkanInstanceID`), and the fragment stage gets it
  through a flat varying, so M3.9's indirect draws need no push per draw.
- **The variant is lod 0, or the lod the engine set**: retail's distance LOD choice is dropped now
  (decision 10) rather than kept until M3.8. The scene pass stays cheap on Dalian Plant (below).
- **A blended material goes to the transparent bucket** as well as an instance below opacity 1;
  vanilla static materials import as opaque or cutout (M3.5), so only fades reach it now.
- **The counters**: `Device::addCount` writes `n:<name>=<value>` into the timing file, and
  `frametimes.py` prints them per label. The per-type counts come from a census of the
  `ObjectDrawer`'s two sets after its deferred pass (`Mesh/ObjectCensus.cpp`), which runs only while
  timing is on; it keeps a copy of each bundled mesh's part matrices and each skinned mesh's bones to
  count the changed ones. M3.7's adapter can take the counting over.

Counts on Dalian Plant (single player, 16 players with bots), the fly-over with the frame cap off
(6,332 frames past loading; p50 and max per frame):
- Static: 38/170 live instances, 293 registered at the end (registration is lazy, so the number
  grows as the camera reaches new statics), 74/359 draws. Changed transforms: 0 throughout; no
  static moved. Uploads: 0 bytes at p50; 160 bytes when an instance's fade changes, 41 KB in the
  frame that registers a new view's statics.
- Bundled: up to 15 in the walk, 61 part matrices, 43 changed. Where they are in view (the spawn
  screen, the ground views), 36 of 57 parts change every frame.
- Skinned: up to 3 soldiers in view, 25 bones, 24 changed every frame.
- So M3.11 and M3.12 upload every walked bundled and skinned instance's matrices each frame:
  comparing saves little while they are in view.
- Times: the scene pass's GPU time is p50 0.19 ms, p95 0.63 ms; the touches 0.01 ms per frame in
  all (p99 0.02); the whole `ObjectDrawer` call p50 0.01 ms, p95 0.12 ms.

Checked: `tools/rendvk/reload.txt` on Dalian Plant loads, reloads and quits through the menu with 0
validation errors and 0 warnings. Both unloads leave the scene with 0 instances (the 181 meshes stay
with their templates); the script now waits for the scene's `empty` line after the disconnect.
Statics draw as before in both loads. The D3D9 flavour still builds. Not checked: another map (the
scene names nothing per map; Strike at Karkand's dirt and crack instances go through the same parts),
a dense bot fight (the counts above saw at most 3 soldiers and 15 bundled meshes), the MSVC gates
(not available on this machine), and a device re-creation (the tables are re-uploaded from their
copies, but the pool's records would be stale, as before).
