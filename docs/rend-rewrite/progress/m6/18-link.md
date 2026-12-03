# M6.18 The link without D3D9

Status: see the [index](../m6-retail-finish.md). After M6.15, M6.16, M6.17.

## Scope

No Direct3D 9 in the Vulkan build (PLAN.md; decision 9).

- `BF2_REND_VK_REPLACED` (`RendVk.cmake`) lists the draw layer: `DiceEffect`, `Effect`,
  `FXParameter`, `ShaderManager`, `Ra/`, `StateManager`, `RenderQueues`, `BufferManager`,
  `QueryManager`, `RendDX9Draw`, `ResourceManager`, `ResourceTracer`, `TextureAtlas`, and
  `TextureManager`'s draw-layer parts; what the engine still calls on them is answered by the retail
  layer.
- `bf2_client` links without the stand-in (`D3D9Off/`), the forwarding layer, the D3DX
  implementations, the effect libraries, vkd3d-shader and MojoShader.
- The Vulkan build compiles against `Platform/Gfx/D3D9Subset.h` (the plain D3D types the shared
  headers name), not DXVK's headers: the rend-vk preset needs no DXVK. The shared retail headers keep
  their D3D types.
- `tools/rendvk/run.py` and `~/games/openbf2/play.sh` stop passing a warm effect cache for rend-vk.
- The README's stand-in, texture-bridge and draw-census sections are rewritten or removed.

## Done when

The Vulkan build links without the D3D9 stand-in and DXVK, every script passes, and the D3D9 flavour
(linux-client) still builds.

## Notes

- 2026-12-03: planned (decision 9).
- 2026-12-03, from M6.17: the debug drawers (circle, sphere and plane meshes, the line and block
  graphs, `EditorSpline`) begin pass 0 and call `rendererDrawPrimitive` and
  `rendererDrawIndexedPrimitive` (`StateManager.cpp`) whatever the effect answers; with
  `StateManager` replaced, those two refuse. The only D3D9 objects still created on the stand-in are
  `QueryManager`'s two capability probes (an occlusion and an event query) at start-up.

### 2026-12-03 — what still reached D3D9

- The link without the stand-in and the D3DX and effect libraries missed only 17 D3DX functions,
  `Direct3DCreate9` and the stand-in's `bridge::endFrame`. A run's counters showed little more:
  `QueryManager`'s two probes, the device's `Reset`, the start-up state the state manager and
  `rendererNullSetResources` issue, and the fog's render state each frame. Neither lists calls a
  run does not reach, so the census was made by the compiler: with `IDirect3D9` and
  `IDirect3DDevice9` declared without methods, 20 renderer units no longer compiled (about 115 call
  sites); with every D3D9 interface method-less, 34 did, the other 14 only for null-guarded
  `Release` and `PreLoad` calls on objects that cannot exist once the device is gone. The owner chose
  the device guard (decision 13), with the D3DX functions undeclared as well.

### 2026-12-03 — the link

- `Adapter/RendererInit.cpp` creates no Direct3D object or device. The caps record is our own, with
  the values the stand-in reported (printed from its `fillCaps` against DXVK's headers, so the
  renderer's choices are unchanged); the format queries answer from `Texture/Formats.h`; the x87
  control word is set to single precision as Direct3D 9 sets it without `D3DCREATE_FPU_PRESERVE`
  (the stand-in's `CreateDevice` did it until now). `RendDX9InitShared.inc` lost the bodies that
  call the device or the Direct3D object to each device side (`RendDX9Init.cpp` keeps them
  unchanged), with seams for the Direct3D object's creation and release, the native depth candidate,
  the backend test and the texture memory.
- `StateManager.cpp` and `QueryManager.cpp` leave the Vulkan build. `Adapter/StateManager.cpp`
  keeps the push bracket (renderFrame's check), the device-lost listener (Renderer slot +0xB8) and
  silent setters, and refuses `rendererDrawPrimitive`, `rendererDrawIndexedPrimitive` and
  `stateManagerClear` once each (the debug drawers' draws, as M6.17 noted). The query manager's
  bookkeeping moved unchanged into `QueryManagerShared.inc`; `Adapter/Queries.cpp` supports no query
  type. `RaStreamDataEditable.cpp` (no users since M4.6 and M5.5) and the atlas builder
  (`TextureAtlasBuilder/`) are not built.
- Not replaced, against the plan's list: `RenderQueues` (its one device use was an unreachable
  lookup-texture builder, now out of the Vulkan build; the rest is the profilers, the Ra constants and
  the fog the engine still uses), `ResourceManager`, `ResourceTracer` (no device use),
  `TextureManager` and `Texture` (a few hooks: no device reference, no D3DX save, the D3D9 lock arms
  out). The compiler, not the list, decides what had to change.
- The D3DX maths in use (the shadow frustums' look-at, orthographic and matrix products, Swiff's and
  the fonts' matrix products, the name tags' rotations, the editable road's bounds) are
  `Adapter/Maths.h`, computed as `Platform/Gfx/Metal/D3DXMath.cpp` computed them;
  `raVertexDeclarationCached` makes our CPU declaration (`cpuVertexDeclaration`).
- Paths that render, capture or save through D3D9 or D3DX log once (`d3d9PathRefused`) and do
  nothing: `renderer.makeTopWorldScreen`, Renderer slot +0x60's top-down capture,
  `HemiMapManager::makeHemiMap`, `EnvMapManager::generateEnvMaps`, `RoadEditable::projectToTerrain`,
  the bundled and static mesh optimisers, the movie recording, `textureAtlasBuild` (answering true,
  as retail does for a failed build), `textureManagerSaveTexture`,
  `TextureManager::copyRenderTargetToSurface` and `ResourceManager::reserveVideoMemory`. A lock of a
  texture without an image stops (`textureWithoutImage`): nothing could be written.
- The build: `bf2_client` links `bf2_rendvk_gfx`, libpng and libjpeg directly and compiles the hitch
  trace itself; `BF2_REND_VK` turns the DXVK and effect checks off, so configuring needs neither
  `BF2_DXVK_ROOT` nor `BF2_FX_NATIVE_DEPS`. `D3D9Off/`, `gen_d3d9off.py`, the draw census
  (`BF2_REND_VK_CENSUS`, `census.py`) and the effect facade's census hooks are gone.
- The warm cache stays (owner decision): with no effects compiled it is the GPU driver's pipeline
  cache. A cold `reload` (run `20261203-111808-m618-cold`) took 50 s against 34 s warm: start-up to the
  menu about 13 s longer, the first Dalian Plant load 8.6 s against 4.8 s. `play.sh` passes DXVK's
  library path for the D3D9 build only; the agent cache's stale `effects/` (1.6 GB) is deleted.

### 2026-12-03 — check

Run `20261203-113008-m618-all`, every script (44): 43 pass, validation clean in each, loads 4.5 to
5.0 s; `reload` scores 13.6/13.6/18.0 as in M6.17, and no refusal is reached beyond M6.17's
`DebugLineDrawer`. `decals` misses its world decal (twice; `dalian`, which runs the same body, passes
it): the random spawn put the soldier on grass beside a wooden wall, which takes attached holes, and
small-arms fire leaves no decal on terrain, so a world decal there needs an explosion within the
short run. No refusal or D3D9 path is involved; the owner took the task as done. A fresh configure
of the Vulkan build without `BF2_DXVK_ROOT` and `BF2_FX_NATIVE_DEPS` succeeds; the D3D9 flavour
(`linux-client`) builds. The Windows MSVC gates were not run (no MSVC on this machine); the changes
to shared files are guarded by `BF2_REND_VK` or keep the D3D9 bodies unchanged.
