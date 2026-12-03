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
  source inventory ([macos-d3d9-inventory.md](../../../heritage/macos-d3d9-inventory.md), produced by
  `tools/macos/d3d9_inventory.py`) and the effect request set
  ([macos-c-fx-permutations.md](../../../heritage/macos-c-fx-permutations.md)). Result: the boundary section
  in [README.md](../README.md) updated, and the tasks after M0.2 revised if the boundary does not
  hold.
- [x] **M0.2 New renderer flavour.** Done: see the notes below. A build option that selects the new draw layer for the
  renderer image, on the `linux-client` preset. `RendDX9` keeps building from the same tree.
  First decide where the new draw halves of the geometry renderers live (see the M0.1 notes:
  most likely split draw functions into their own files and select them in the manifest). Write
  the build and run section of the README.
- [x] **M0.3 D3D9 off.** Done: see the notes below. In the Vulkan build, DXVK is not loaded. The forwarding layer's
  `Direct3DCreate9` binds to a stand-in in `Code/RendVk/D3D9Off/` instead. The stand-in keeps
  resources in CPU memory, so loading code works, and skips every draw, clear and state change
  with one log line per method. The client starts and reaches the menu loop with a blank window.
- [x] **M0.4 Clear the screen.** Done: see the notes below. Vulkan instance, device and swapchain on the client's SDL3
  window (`Code/RendVk/Gfx/`, no D3D types), created by the stand-in's `CreateDevice`, cleared
  and presented by its `Present`. Validation layers on in debug builds.
- [x] **M0.5 Slang shader pack.** Done: see the notes below. Pin a Slang release, compile `.slang` sources to SPIR-V in
  CMake, package them into a shader pack the renderer loads at startup, and draw one hard-coded
  pipeline from it (a fullscreen triangle is enough).
- [x] **M0.6 Resources.** Done: see the notes below. Our own handles for buffers and textures, VMA allocation, staging
  uploads, and the format and usage enums that keep Vulkan types out of the renderer.
- [x] **M0.7 Frame loop and bindless.** Done: see the notes below. Frames in flight on timeline semaphores, per-frame
  transient allocations, and one bindless descriptor table for textures and buffers.

## Summary

Closed 2026-11-27. The done condition holds: with `BF2_REND_VK=ON` the client starts on its own
Vulkan device, clears the screen and draws a pipeline from the Slang shader pack, with no
validation messages including synchronization validation; the D3D9 flavour still builds from the
same tree (M0.7); every D3D9 draw, clear and state call reaches the stand-in, which skips it and
logs it once.

What was learned:

- The engine-facing boundary holds, but there is no single draw seam below it: each geometry
  renderer's draw function is the boundary (M0.1). Draw halves move into their own files and the
  flavour's manifest swaps them (M0.2).
- With no D3D9 device at all, loading code still needs one, so a CPU-side stand-in answers it
  (M0.3). Its call counts are the work list for M1: the menu is `DrawPrimitive` and
  `DrawPrimitiveUP`, plus `Clear`, `UpdateSurface`, `StretchRect` and `GetRenderTargetData`.
- The graphics layer now has what the renderer builds on: device and swapchain, shader pack,
  buffers and textures with staging uploads, frames in flight on one timeline, per-frame transient
  memory and a bindless table with one shared pipeline layout.
- Slang needs two adjustments: one binding per texture view type (it refuses aliased arrays), and
  warning 41012 off because `Sample` misreports a profile upgrade.

Changes to the plan: the D3D9-off stand-in (old M0.3 onward renumbered), and the owner decisions
to pin Slang 2026.22.1 from the release binary and vendor VMA 3.5.0, all recorded in the README's
decisions. Left for later: render-target layouts and command recording between presents (M1),
writable storage buffers in the table (first compute pass), and the swapchain output format (M1
or M4).

## Notes

Newest first. Tag each entry with the task ID.

### 2026-11-27 — M0.7 done

Frames in flight pace on the device timeline, each frame has transient memory, and one bindless
descriptor table holds every sampled texture, storage buffer and sampler. The check triangle now
reads its vertices and samples its texture through the table, takes its rotation from transient
memory, and turns one degree per frame.

- Frames: the per-frame fences are gone. Each of the two frame slots records the serial its submit
  signalled. A slot is opened by the first transient allocation or present after the previous
  present, and opening waits on the timeline for that serial, two presents back, as the fence wait
  did. A frame that presents nothing (minimised window, out-of-date acquire) drops its transient
  memory and keeps its slot. The acquire semaphore and command pool are reused only after the wait.
- Transient memory (`Gfx/Transient.cpp`, `Device::transient(size, alignment)`): each slot owns a
  list of 4 MB upload-memory blocks (`Memory::upload` buffers, so they have handles and a GPU
  address and can be bound as vertex, index, uniform, storage or indirect data). Allocations are
  linear at a power-of-two alignment up to 256. A frame that needs more gets another block, which
  the slot keeps; the device logs when a slot grows past one block and reports the block count and
  the largest frame at destruction.
- Bindless table (`Gfx/Bindless.cpp`, `Shaders/bindless.slang`): one descriptor set with
  update-after-bind and partially-bound bindings: 2D, 2D-array, cube and 3D textures (0-3, one
  shared index space, a texture written only into the binding of its view type), samplers (4) and
  storage buffers as `ByteAddressBuffer` (5). Sizes on this GPU: 16384 per texture binding, 8192
  buffers, 256 samplers; each is lowered to the GPU's update-after-bind limits and the device is
  refused below 1024/1024/64. A sampled texture and a storage buffer get their index at creation
  (`Device::descriptor`); the index is pointed back at a placeholder and reused once the timeline
  passes the resource's last use. Index 0 of every binding is a placeholder: an opaque black texel
  (what D3D9 reads without a texture) in each view type, and a zeroed 256-byte buffer. Samplers
  (`Device::sampler(SamplerDesc)`) are created on first use and kept; sampler 0 is the default
  (linear, wrap). `SamplerDesc` covers the D3D9 sampler states: min/mag/mip filters (mip "none"
  clamps to one level), address modes, three border colours, anisotropy, mip bias and min LOD.
  The device now enables `samplerAnisotropy`.
- One pipeline layout for every pipeline: the table as set 0 and 128 bytes of push constants for
  all stages. Buffers are still reachable by device address too; the check reads its vertices
  through the table and its per-frame constants through a pointer, so both paths are used.
- Upload batches now open and close with `ALL_TRANSFER` barriers instead of `COPY`, so clears and
  fills recorded into a batch (the placeholders) are covered.
- Slang: `-warnings-disable 41012`. Slang reports `Texture2D.Sample` as a profile upgrade, listing
  the capabilities of every lowering (sparse residency, min-LOD, derivative control); the module it
  emits declares only `Shader`, `RuntimeDescriptorArray` and `PhysicalStorageBufferAddresses`.
  spirv-val and the validation layer still check what a module declares.
- Slang refuses two arrays at one binding (E39001, overlap), so the texture view types have a
  binding each instead of aliasing one. Writable storage buffers need a decision when the first
  compute pass comes: a `RWByteAddressBuffer` view of binding 5 would alias it the same way.

Checked (same machine as M0.4):

- `bf2_rendvk_gfx`, `bf2_rendvk_forward` and `bf2_client` build with no warnings. `triangle.spv`
  passes `spirv-val --target-env vulkan1.3`.
- Quit through the menu's Quit button after 500 frames: the table was created at the sizes above,
  the upload check read back intact, and the device was destroyed after 515 presents with 0 errors
  and 0 warnings, no live resources reported, 2 transient blocks, at most 32 bytes in one frame.
- The same with synchronization validation for 2000 frames: 0 errors, 0 warnings.
- A stress build, not committed, run under synchronization validation for 600 frames and quit
  through the menu: 4 KB transient blocks and 1000 allocations per frame at alignments 16 and 256
  (each address checked), so each slot grew to 48 blocks; a 4x4 texture and a storage buffer
  created, uploaded and destroyed every frame while two frames were in flight, the triangle
  sampling the new texture every other second. 0 errors, 0 warnings; texture indices never went
  above 4 with three alive, so freed indices were reused. Frames read back from the swapchain in
  the same build showed the checkerboard through the table at the expected angle, and the texture
  created that frame at a reused index (its colour, not the placeholder).

- The D3D9 flavour (`linux-client` preset, option off) configured and built `bf2_client` from
  this tree in a fresh directory, with no `RendVk` sources in it. This is the first full D3D9
  rebuild since M0.2.

Not checked: a minimised window and an out-of-date acquire (the paths that drop a frame), cube,
3D and array textures in the table (only their placeholders were written), samplers other than
the default and the nearest one, a full table, and anisotropic filtering on screen.

### 2026-11-27 — M0.6 done

The graphics layer has its own buffers and textures, allocated through VMA and filled through
staging uploads. The check now draws its triangle from an uploaded buffer and copies an uploaded,
mip-mapped texture into the frame's corner.

- Owner decision: VMA is vendored as a pinned header, v3.5.0 (2026-10-26, the newest tag), in
  `Code/RendVk/External/vma/` with its MIT license. The README there records the commit and the
  SHA-256 of both files. There is no Arch repo package; AUR, configure-time fetching and a deps
  directory were the other options. `Gfx/Vma.cpp` compiles the implementation without warnings.
  The header is a system include, so it raises no warnings in our files.
- Public types (`Gfx/Resources.h`, no Vulkan types): `Buffer` and `Texture` handles (slot index and
  generation, so a stale handle is refused, not aliased), `Format` (the colour, BC and depth
  formats BF2 content and the renderer need, with a `formatInfo` block table), `Memory` (gpu,
  upload, readback), `BufferUsage`, `TextureUsage`, `TextureType` (2D, cube, 3D), and the two
  descriptions. The `Device` methods are `createBuffer`/`createTexture`, `destroy`, `mapped`,
  `address` (buffer device address), `upload` for buffers and for one texture mip/layer (any row
  pitch), `flushUploads` and `waitIdle`.
- `Device::Impl` moved to `Gfx/DeviceImpl.h` so `Resources.cpp` can share it.
- Every buffer gets transfer and device-address usage. Upload and readback memory must be
  host-coherent, which every desktop GPU offers; the cost is a refusal on a GPU without it, not a
  silent missing flush. Render targets get dedicated allocations. `createTexture` checks the
  format and size against `vkGetPhysicalDeviceImageFormatProperties`, so for example `d24UnormS8`
  is refused where the GPU lacks it.
- Uploads are recorded into an open upload batch, a command buffer from its own pool. It opens with
  a barrier that waits for all earlier work, because frames in flight may still read what is
  overwritten. It closes with a barrier that makes the copies visible to all later work and to the
  host. `present` submits the batch before the frame. Staging is 16 MB host-visible chunks, filled
  linearly at 16-byte alignment, with a dedicated chunk for anything larger. Past 64 MB open the
  batch is submitted, and past 192 MB in flight the CPU waits for the oldest submission. Up to
  four chunks are kept for reuse.
- A sampled texture rests in `SHADER_READ_ONLY_OPTIMAL`: creation records the transition from
  undefined, and each upload goes read-only, transfer-dst, read-only for its subresource only.
  Render-target layouts are left for render passes (M0.7/M1). Uploads into one range twice before
  a flush are not ordered against each other; nothing does that yet.
- Ahead of M0.7, the device has one timeline semaphore. Every submission, upload batches and
  frames, signals its next value (the serial). Destroyed resources and retired staging are freed
  once the timeline passes the last serial that can use them. Frames still pace on their fences;
  M0.7 replaces those with the timeline.
- Device creation now ends with a check. It uploads the triangle's vertices (a gpu storage buffer,
  read in `triangle.slang` through a pointer passed as a push constant) and a 64x64 RGBA8 texture
  with four mip levels, each a checkerboard in its own colour. Mip 0 is uploaded with padded rows.
  The check then copies the buffer and mip 1 back into a readback buffer, waits, and compares. A
  mismatch fails device creation. Each frame blits the four levels side by side at 96x96 into the
  top-left corner. Like the check pipeline, this goes when the renderer draws its own work (M1).
- The device destructor reports buffers and textures still alive and destroys them, so a leak is
  logged rather than left for VMA's assert, which this RelWithDebInfo build compiles out.

Checked (same machine as M0.4):

- `bf2_rendvk_gfx`, `bf2_rendvk_forward` and `bf2_client` build with no warnings. `triangle.spv`
  passes `spirv-val --target-env vulkan1.3`.
- Quit through the menu's Quit button after 500 frames: "upload check: vertex buffer and texture
  mip 1 read back intact (21856 bytes staged)", then the device was destroyed after 524 presents
  with 0 errors and 0 warnings and no live resources reported.
- The same with synchronization validation (`VK_KHRONOS_VALIDATION_VALIDATE_SYNC=1`,
  `..._SYNCVAL_FULL_VALIDATION=1`) for 2000 frames: 0 errors, 0 warnings.
- Staging limits shrunk for one build (4 KB chunks, flush at 8 KB, wait at 16 KB), so the check's
  uploads went through new chunks, an oversized chunk, a mid-batch submit and CPU waits. The check
  read everything back intact, and the run under synchronization validation quit with 0 errors and
  0 warnings. The limits were then restored.
- A desktop screenshot during a run showed the four checkerboards (orange, green, blue, magenta,
  mip 0 to 3) in the top-left corner and the triangle in the same colours as before.

Not checked: resources destroyed while frames are in flight (only the readback buffer is, after a
wait), cube and 3D textures, BC formats, uploads with a texture larger than one chunk, and the D3D9
build, which this change does not touch (`Code/RendVk/` and docs only).

### 2026-11-27 — M0.5 done

The Vulkan build compiles its shaders from Slang into a shader pack, and the window shows a
triangle drawn by a pipeline from that pack over the M0.4 clear.

- Owner decision: Slang 2026.22.1 (a point release, one week old; 2026.23 was one day old),
  official release binary. It is extracted to `~/games/openbf2/deps/slang-2026.22.1` and checked
  against the release's SHA-256. Setup is in the README. `RendVk.cmake` finds `slangc` through
  `BF2_SLANG_ROOT` and stops at configure if its `-version` is not the pin.
- Compile: `slangc <file> -target spirv -profile spirv_1_6 -fvk-use-entrypoint-name
  -warnings-as-errors all`, one module per `.slang` file with all its entry points under their
  source names. slangc writes a depfile, so a change to an imported module rebuilds the files that
  import it. Only the pack step and the shaders whose source changed run again.
- Pack: `tools/rendvk/pack_shaders.py` writes `bin_linux/rendvk/shaders.pak`, a small header with
  the slangc version, a name table and the SPIR-V words (format in `Gfx/ShaderPack.h`).
  `bf2_client` depends on the pack target. `gfx::ShaderPack` loads the file, checks the magic,
  version, bounds, alignment, unique names and the SPIR-V magic of each module, and has no Vulkan
  types.
- Device: `Device::create` loads the pack (`DeviceDesc::shaderPack`, else
  `BF2_REND_VK_SHADER_PACK`, else beside the executable through `SDL_GetBasePath`) and creates
  the check pipeline before the first swapchain. The swapchain format is now picked once, in its
  own step, so the pipeline can be created for it. `presentClear` is now `present`: clear, draw
  three vertices with the check pipeline, present. Pipelines have no cache yet.
- `Shaders/triangle.slang` places the triangle from the vertex index alone, with no vertex
  buffer and no descriptors. It uses `SV_VulkanVertexID`: `SV_VertexID` subtracts the base vertex
  and pulls in the `DrawParameters` capability, which needs the `shaderDrawParameters` feature
  that the device does not enable. The check pipeline is temporary and goes when the renderer
  draws its own work (M1).

Checked (same machine as M0.4):

- `bf2_rendvk_gfx`, `bf2_rendvk_forward` and `bf2_client` build with no warnings. A second
  build does nothing; touching `triangle.slang` reruns only slangc and the pack step. The built
  module passes `spirv-val --target-env vulkan1.3`. The packer rejects a file that is not SPIR-V.
- A 30 s menu run (`--skip-intros --seconds 30`, copied profile state) exited 0 after 2798
  frames at the 100 fps cap, with validation on and 0 validation messages. Peak RSS 253 MB.
- A run that quits through the menu's Quit button (`click 1082 17` after 500 frames) destroyed
  the device after 525 presents with 0 errors and 0 warnings.
- A desktop screenshot during a run showed the RGB triangle over the clear colour.
- `BF2_REND_VK_SHADER_PACK` pointing at a missing file: `CreateDevice` logs the path and fails,
  and the client exits 1 with no frames. The same happens for a pack whose module offset points
  past the end of the file ("has a module outside the file") and one whose module name was
  changed ("has no module 'triangle'").

Not checked: the D3D9 build, which this change does not touch (`Code/RendVk/`, `RendVk.cmake`,
`tools/rendvk/` and docs only).

### 2026-11-27 — M0.4 done

The Vulkan build now has its own device and swapchain on the client's window, and the window shows
a clear colour instead of staying blank.

- `Code/RendVk/Gfx/Device.{h,cpp}`, built as `bf2_rendvk_gfx` (Vulkan and SDL only). The header
  exposes `gfx::Device` with `create`, `setPresentMode` and `presentClear`. No Vulkan, SDL or D3D
  types appear in it; the Vulkan state is behind a pimpl.
- `Device::create` makes a Vulkan 1.3 instance with SDL's surface extensions and a surface on the
  SDL window. It then picks a GPU and creates the device. A GPU qualifies if it has Vulkan 1.3,
  `VK_KHR_swapchain`, a queue family that draws and presents, and every feature the plan's
  baseline needs. Those features are enabled now, so that M0.7 cannot run into a missing one:
  dynamic rendering, synchronization2, timeline semaphores, the descriptor-indexing set for
  bindless, and buffer device address. A discrete GPU wins over an integrated one.
- Swapchain: B8G8R8A8 or R8G8B8A8 UNORM with sRGB non-linear colour space, at least three
  images, at the window's pixel size. FIFO for vsync. For `D3DPRESENT_INTERVAL_IMMEDIATE` it uses
  mailbox, falling back to immediate and then FIFO. It is rebuilt when acquire or present reports
  out-of-date or suboptimal, or when the present mode changes. While the window has no area, the
  frame is skipped. UNORM is a placeholder: the output format is decided with the look (M4) or
  when the menu draws (M1).
- Each frame: two frames in flight, each with a command pool, a fence and an acquire semaphore.
  There is one render-finished semaphore per swapchain image, as present-wait reuse requires.
  The clear is a dynamic-rendering pass with a clear load op, between two synchronization2
  barriers. M0.7 replaces the fences with a timeline semaphore.
- Stand-in hooks (`D3D9Off.cpp`): `CreateDevice` creates the `gfx::Device`, and fails with
  `D3DERR_NOTAVAILABLE` if Vulkan cannot start. `Present` calls `presentClear` with a fixed
  colour (0.10, 0.14, 0.22). `Reset` passes on the present interval. The engine's own `Clear`
  calls stay skipped. The stand-in device owns the `gfx::Device`, so releasing the D3D9 device
  destroys it.
- Validation: on in every build type except Release and MinSizeRel. `BF2_REND_VK_VALIDATION=0|1`
  overrides that. If the layer is missing, a line is logged and the device runs without it.
  The plan said "debug builds", but the `linux-client` preset builds RelWithDebInfo, so under
  that reading validation would never run; this reading keeps it on in the build we use.
- Found during the checks: `SDL_Vulkan_DestroySurface` does nothing once SDL's video subsystem
  has shut down, and the renderer deinit runs after that. The validation layer reported the
  leaked `VkSurfaceKHR`. The surface is now destroyed with `vkDestroySurfaceKHR`.

Checked (validation layers 1.4.363.1, RTX 2060, NVIDIA driver, KDE Wayland):

- `bf2_rendvk_gfx`, `bf2_rendvk_forward` and `bf2_client` build with no warnings.
  `-Wmissing-field-initializers` is off for the graphics layer only, because the
  `VkFooInfo info{sType}` idiom zero-fills the other fields on purpose.
- A 30 s menu run (`--skip-intros --seconds 30`, copied profile state) exited 0 after 2778
  frames at the 100 fps cap, with validation on and 0 validation messages. Peak RSS 243 MB.
- A run that quits through the menu's Quit button (input script: `click 1082 17` at 1280x800,
  after 500 frames) runs `deinitDll`. The device is destroyed after 525 presents with 0 errors
  and 0 warnings, including `vkDestroyInstance`'s leak check.
- A desktop screenshot during a run shows the window filled with (25, 36, 56), which is the
  clear colour.

Not checked:

- Window resize, minimise and fullscreen. The window is not resizable, and the rebuild paths
  have not been triggered.
- A `Reset` that changes the present mode.
- The video options menu, a map load, and X11.
- The D3D9 build was not rebuilt. This change touches only `Code/RendVk/`, `RendVk.cmake` (read
  only with the option on) and docs.

### 2026-11-27 — M0.3 done

The Vulkan build no longer loads DXVK. `bf2_client` links `bf2_rendvk_forward`: the generated
forwarding wrappers built a second time, with `Code/RendVk/D3D9Off/D3D9Off.cpp` in place of
`D3D9Forward/Native/Loader.cpp`. Its `bf2fwd_GetProc` answers `Direct3DCreate9` with the
stand-in and stops with `[FRONTIER]` for anything else. The DXVK checks still link
`bf2_dxvk_forward` and are unchanged.

How the stand-in is built:

- `tools/rendvk/gen_d3d9off.py` reads the forwarding generator's parsed model of
  `D3D9Subset.h` and writes `D3D9Off/Generated/D3D9OffGenerated.h`: a default body for each of the
  232 methods of the 13 concrete interfaces. Setters, draws, clears and similar are *skipped*
  (D3D_OK); everything else is *refused* (D3DERR_INVALIDCALL, interface out-pointers nulled). Each
  method counts its calls and logs the first one. Run it again after changing the subset;
  `--check` reports a stale file.
- `D3D9Off.cpp` overrides what has to work: resource creation, CPU-memory locking of textures,
  cube and volume textures, surfaces and buffers, descriptions, sub-object reference counting
  (texture levels and the back buffer share their container's count), every state setter and
  getter, shaders and declarations (bytecode and elements copied), queries (complete at once,
  zero occlusion pixels), the swap chain, Shader Model 3 caps, and SDL3 display modes.
- At exit the stand-in prints how often each reached method was called.
- The subset leaves trailing methods off some interfaces (`AddDirtyRect`, `GetDC`, `ReleaseDC`,
  four swap-chain methods); `D3D9Off.cpp` writes those by hand.

Checked:

- `bf2_rendvk_forward` compiles with no warnings; `bf2_client` links.
- A 30 s menu run (`--skip-intros --seconds 30`, copied profile state) exited 0 after 2761
  frames at the menu's 100 fps cap, with a blank window. Peak RSS 193 MB (the M0.2 run with DXVK:
  398 MB). No method was refused. The summary, which is also the work list for drawing the menu:

  | Calls | Method |
  | --- | --- |
  | 52440 | `DrawPrimitive` |
  | 35881 | `DrawPrimitiveUP` |
  | 5525 | `Clear` |
  | 2761 | `BeginScene`, `EndScene` |
  | 2760 | `Present` |
  | 2 | `UpdateSurface` |
  | 1 | `GetRenderTargetData`, `StretchRect`, `Reset` |

Not checked: loading a map, the video options menu (display modes come from SDL now), and
shutdown paths other than the `--seconds` exit.

### 2026-11-27 — M0.3 plan: D3D9 off

Owner decision: the Vulkan build uses its own device, and no D3D9 device is created; unported
paths log and are skipped. Tasks M0.3 to M0.6 had not started and were renumbered: the old M0.3
("clear the screen") is now M0.4, and the later ones moved up by one.

Why a stand-in is needed: renderer code creates textures, buffers, shaders and render targets
through the device while the menus and maps load, long before anything draws. Without a device
object, all of that dereferences null. The stand-in answers those calls with CPU-side objects and
does no GPU work.

Where it plugs in: on Linux the renderer does not link DXVK. The generated forwarding layer
(`bf2_dxvk_forward`, `Platform/Gfx/D3D9Forward/`) defines `Direct3DCreate9`, wraps every D3D9
interface, and binds `libdxvk_d3d9.so.0` at run time through `bf2fwd_GetProc`
(`D3D9Forward/Native/Loader.cpp`). The Vulkan build replaces that loader with one that returns
the stand-in's `Direct3DCreate9`, so neither the renderer nor the wrappers change.

Library layout, so that D3D and Vulkan headers never meet in one translation unit:

- `Code/RendVk/Gfx/`: the graphics layer. Vulkan and SDL only, no D3D or engine headers.
- `Code/RendVk/D3D9Off/`: the stand-in, compiled against DXVK's D3D9 headers like the forwarding
  layer. It calls the graphics layer for device creation and present.
- `Code/RendVk/*.cpp` inside the renderer image: the draw halves, later.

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
