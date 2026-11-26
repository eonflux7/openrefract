# M0: Foundations

Goal and done condition: see [PLAN.md](../PLAN.md).

Status: `[ ]` todo, `[~]` in progress, `[x]` done (commit), `~~struck~~` dropped.

## Tasks

- [x] **M0.1 Boundary spike.** Done: see the notes below. Trace two paths end to end and write down what crosses the
  assumed boundary:
  - a static mesh, from template load to its draw call;
  - Swiff, from `ISwiffRender` to the device.

  Look for D3D9 use outside the draw layer (direct device calls, raw vtable slots such as
  `Geom/NativeGeometrySlots.h`), effect handles or D3D resources held by geometry objects, and
  render targets or textures that the HUD, menus or engine read back. Start from the existing
  source inventory ([macos-d3d9-inventory.md](../../macos-d3d9-inventory.md), produced by
  `tools/macos/d3d9_inventory.py`) and the effect request set
  ([macos-c-fx-permutations.md](../../macos-c-fx-permutations.md)). Result: the boundary section
  in [README.md](../README.md) updated, and the tasks after M0.2 revised if the boundary does not
  hold.
- [x] **M0.2 New renderer flavour.** Done: see the notes below. A build option that selects the new draw layer for the
  renderer image, on the `linux-client` preset. `RendDX9` keeps building from the same tree.
  First decide where the new draw halves of the geometry renderers live (see the M0.1 notes:
  most likely split draw functions into their own files and select them in the manifest). Write
  the build and run section of the README.
- [ ] **M0.3 Clear the screen.** Vulkan instance, device and swapchain on the client's SDL3
  window, validation layers in debug builds, a clear colour presented each frame through the
  renderer's existing present path. Every other draw path stops visibly.
- [ ] **M0.4 Slang shader pack.** Pin a Slang release, compile `.slang` sources to SPIR-V in
  CMake, package them into a shader pack the renderer loads at startup, and draw one hard-coded
  pipeline from it (a fullscreen triangle is enough).
- [ ] **M0.5 Resources.** Our own handles for buffers and textures, VMA allocation, staging
  uploads, and the format and usage enums that keep Vulkan types out of the renderer.
- [ ] **M0.6 Frame loop and bindless.** Frames in flight on timeline semaphores, per-frame
  transient allocations, and one bindless descriptor table for textures and buffers.

## Notes

Newest first. Tag each entry with the task ID.

### 2026-11-27 — M0.2 done

`BF2_REND_VK=ON` on the `linux-client` preset builds the renderer image with the Vulkan
flavour; off, the build is the D3D9 renderer, unchanged. The README's "Building and running"
section has the commands and the rules for where code lives.

- New code lives in `Code/RendVk/`, outside `Code/BF2/`, because every `.cpp` under
  `Code/BF2/` is globbed into the engine image (`CMakeLists.txt`, `bf2_component_paths`) and
  into the MSVC all-TU build (`Code/Build/build.cmd`).
- `Code/RendVk/RendVk.cmake` is included twice from the root `CMakeLists.txt`: before
  `add_library(bf2_renddx9_static ...)` to edit the source list (replaced files, added files),
  and after it to add `BF2_REND_VK=1` and the Vulkan headers. `bf2_client` links
  `Vulkan::Vulkan`; the prelinked renderer object leaves the `vk*` symbols undefined for the
  final link.
- Draw-half porting convention: move a renderer's draw functions into their own `Code/BF2/` file
  first (a pure move), then replace that file in the flavour's manifest.
- The only hook so far: `rendvk::announce()` in `initDll` (`Code/RendDX9Abi/PluginEntry.cpp`).

Checked:

- The Vulkan flavour configures (loader 1.4.363 found) and `bf2_client` builds and links in
  `out/build/rend-vk`, with no warnings from the new or changed files.
- A default configure (option off) contains no `RendVk` sources.
- `-DBF2_REND_VK=ON` on the non-client `linux-x64` preset fails configure, as intended.
- A 20 s menu run (`tools/linux/client.py --skip-intros --seconds 20`, copied profile state,
  output in the session scratchpad) exited 0 after 1778 frames and logged
  `[rend-vk] renderer flavour: Vulkan draw layer (prototype); loader instance 1.4.363` to stderr
  and the renderer log. The menu still draws through D3D9 and DXVK.

Not checked: the D3D9 build was configured but not rebuilt with this change; the only shared-file
edit is an `#if defined(BF2_REND_VK)` block that the default build does not compile.

### 2026-11-27 — M0.1 findings

Source-level trace only: the code was read, nothing was run, so this says which paths exist, not
which a frame reaches. Counts come from `tools/macos/d3d9_inventory.py` on this tree (renderer
scope: 714 D3D9 sites, 478 D3DX, 475 forwarding-helper calls, 954 places that store or pass D3D
types) plus `rg`.

**The outer boundary holds.** No file in `Game/`, `Menu/`, `Scene/`, `IO/`, `Core/`, `Sound/` or
`SwiffPlayerAbi/` names a D3D type. The engine reaches the renderer only through the image's
interfaces. The editor is the exception: 17 files in `Tools/BF2Editor/App/` use D3D9 directly
(ImGui's DX9 backend, frame capture, minimap, texture palette), so the editor stays on `RendDX9`.

**`ISwiffRender` is already API-neutral.** It takes 2D vertex lists, 2x3 transforms, colour
transforms, texture ids, fonts and mask begin/end (`Menu/ISwiffRender.h`). The new renderer can
implement it directly; no D3D concept crosses it. This makes it the natural M1 target.

**The inner boundary (RaShader / RenderQueue / StateManager) does not hold as assumed.** The
first `rg` counts missed it because `Geom/` reaches D3D9 through forwarding helpers and raw
vtable dispatch. `Geom/` and `GeomMisc/` contain 336 direct D3D9 call sites, 206 D3DX sites and
411 helper calls: buffer and texture lock/unlock (about 240), `stateManagerSetRenderState` (48),
draw calls (75), clears (16), render-target and stream binding.

The geometry renderers come in two kinds:

- *Queued.* `StaticMesh`, `BundledMesh`, `SkinnedMesh`, `Terrain` (partly), overgrowth cells and
  the quad-patch adapter fill a `RenderQueueEntry` (`RendDX9/Ra/RaShader.h`) and add it to a queue
  slot. `StaticMesh::drawVanilla` does LOD, light gathering and per-material frustum culling
  itself, then queues one entry per material. Even so, the entry carries a `RaShader*` (an effect
  technique) and D3D texture pointers, playback calls back into the material
  (`StaticMeshMaterial::applyStreams` by vtable slot), and the shadow passes
  (`drawShadowMap`) draw immediately.
- *Immediate.* These run their own effect begin/pass and draw calls: the three particle renderers
  and mesh particles, decals, sky dome, undergrowth, compiled roads, nametags, rain, lightning,
  `XpLightManager`, quad and surrounding patches, `SwiffRender`, fonts, menu quads and the output
  cache, the movie player, loading screen, overlay texture and about 15 debug drawers. Lightmap
  generation and the `*Editable` classes are editor-only.

`Geom/` also stores D3D types in its objects (`Terrain.h` alone has 76 such sites,
`MeshTemplate.h` 14), and reads the `Renderer` object's state by retail offset
(`rendererByte(0x6A4)` and similar, 20 sites). The `Renderer` object in `BF2Render.cpp`, with its
console rows and settings, therefore stays; only its device side is replaced.

**Consequence: the boundary is each renderer's draw function, not one shared seam.** Every
geometry renderer keeps its CPU half (load, cull, LOD, light gathering) and gets its draw half
rewritten against the new layer. The queued renderers share a new queue and material system; the
immediate ones share a helper for dynamic geometry. The alternative, implementing the forwarding
helpers and effect calls on Vulkan, is a D3D9 translation layer again and stays rejected.

**Open, for M0.2.** Where the new draw halves live. Writing `#if` arms through `Geom/` would mix
new code into retail-faithful files. The likely choice is to split each renderer's draw functions
into their own file and let the build manifest pick the `RendDX9` version or the new one. Decide
before writing any Vulkan code.
