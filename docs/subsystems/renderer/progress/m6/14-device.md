# M6.14 The renderer owns the device

Status: see the [index](../m6-retail-finish.md). After M6.3, M6.10.

The first of the four removal tasks (decision 9). Today the stand-in's `CreateDevice` creates the
Vulkan device and swapchain, and its `BeginScene`, `Clear` and `Present` drive the frame; native code
reaches the device through `bridge::device()` (164 calls).

## Scope

The renderer's device side runs on the graphics layer, with no D3D9 device behind it.

- `RendDX9/RendDX9Init.cpp` and `RendDX9/BF2Render.cpp` go on `BF2_REND_VK_REPLACED`; a retail-layer
  `Adapter/Renderer.cpp` takes over their device side (the M5 and M6.10 pattern), and the bodies that
  do not touch the device are shared through `.inc` files. The device side is: creating the device
  and swapchain, `Reset` and display-mode changes (a swapchain rebuild), the device caps the video
  options read (`VideoOptions.cpp`), the display modes, beginning, clearing and presenting the frame,
  and the 26 render-path targets (moved to `gfx`, or dropped where nothing native reads them).
- The frame-latency event query goes (the graphics layer's frame fences already bound the latency),
  and so does the start-up probe (`rendererRenderProbe`).
- `bridge::device()` becomes `rendvk::device()`, owned by the renderer; the remaining bridge
  functions (`pass`, `endPass`, `texture`, `backBufferFormats`) stay for M6.15 and M6.16, answered
  from the renderer's targets instead of the stand-in's.
- The harness's frame capture (`Platform/Linux/FrameCapture.cpp`) reads back through `gfx`.
- Census first: the stand-in's counters with its creation methods counted too, over the scripts
  that reach the menu, a map load, the spawn screen, the HUD and a reload, to name every caller left
  for M6.15 to M6.17.

## Done when

The stand-in creates no device and presents no frame; `spawn`, the HUD's script, a fly-over and
`reload` pass; validation stays clean.

## Notes

- 2026-12-03: planned (decision 9).

### 2026-12-03 — census

The stand-in now counts its creation methods too (`Kind::create`, counted, not logged). Over
`menu-walk`, `session`, `reload`, `dragon-flyover` and `spawn` at the start (run
`20261203-011852-m614-census-head`; `spawn` failed there, its intermittent join, see below):

- The 26 render-path targets (`tex2D fmt21 default rt`) are created on path activation and on every
  reset, and nothing draws into or samples them, except the start-up probe's `StretchRect` into the
  hemi scratch texture. Dropped in the Vulkan build.
- The frame's clears came through the stand-in from `rendererBeginScene`, the world half
  (`BF2RenderWorld.inc`: the no-scene clear, and the depth and stencil clear after the scene) and
  Swiff's margin clear. The first two now clear the screen; Swiff's is M6.15's.
- Left for M6.15 to M6.17: `XpLightManager::createShadowResources` (sets its targets and clears
  them), `UpdateSurface` from the fonts and the name tags, the name tags' vertex and index locks,
  the buffer manager's dynamic buffers, D3DX texture loads and filters, `VideoTarget::copyFrame`, and
  the state, effect, shader and query managers' creations.

### 2026-12-03 — what was built

- `Code/RendVk/Screen/` (new, native, in `bf2_rendvk_gfx`): opens the graphics device on the window
  (`rendvk::device()`), owns the swapchain's depth target (D24S8, or D32S8), resets it (present mode,
  depth at the new size), begins, clears (one pass on the swapchain and the depth target) and
  presents the frame, reads the swapchain back, and lists the display's modes and desktop mode
  through SDL. The graphics layer reports the adapter's identity and device-local memory
  (`gfx::Device::adapter`), which become the D3D9 adapter identifier and the caps' memory.
- `RendDX9Init.cpp`, `RendDX9Draw.cpp` and `BF2Render.cpp` are on `BF2_REND_VK_REPLACED`. Each was
  moved (`git mv`) to a `*Shared.inc` with the device side cut out unchanged into a new `.cpp` of the
  same name that includes it; the Vulkan build includes the same `.inc` from `Adapter/RendererInit.cpp`,
  `Adapter/RendererDraw.cpp` and `Adapter/Renderer.cpp`. The D3D9 device side: device and swap chain
  creation, caps, release, reset and lost device, the three probes; present, begin and end scene and
  the screenshot; the render-path targets, the five frame-latency event queries (now
  `createFrameFences` and `frameFenceTick`, extracted from `initialize` and `renderFrame` unchanged),
  the display-mode list, slots +0x34 and +0x40 (the swap chains) and the desktop mode.
- The Vulkan side: opening the screen then the stand-in's D3D9 device on it (the managers still
  hold their resources there until M6.15 to M6.18); the caps from the stand-in's D3D9 caps with the
  GPU's identity; reset resizes the screen and resets the stand-in (logged when its result changes:
  the inactive window resets every 100 ms); no device is lost; the probes find nothing (multisampling
  and alpha to coverage off, as the D3D9 side finds on a device without them); present ends the
  stand-in's part of the frame (`bridge::endFrame`: the open pass, the texture uploads, the census
  frame), takes the harness capture and presents the screen; the screenshot writes a PNG from the
  readback; no render-path targets, no event queries, one swap chain.
- The stand-in: `CreateDevice` takes the renderer's device and fails if the screen is not open; its
  automatic depth surface is the screen's depth target; `BeginScene`, `EndScene` and `Present` are
  refused and counted. `bridge::device()` is now `rendvk::device()` at every call site.
- `Platform/Linux/FrameCapture.cpp`: the D3D9 capture and the new `bf2LinuxCaptureFrame` share the
  request and record handling; the Vulkan build reads the frame back through the screen.

### 2026-12-03 — runs

Runs `20261203-013348-m614` and `20261203-013933-m614-rerun`, warm cache, 1920x1080; validation 0/0
in every run.

- The stand-in's summary over a fly-over: no `CreateDevice` of a Vulkan device, no `BeginScene`,
  `EndScene` or `Present`; the D3D9 device it still builds is the one the managers keep their
  resources on (until M6.18). It still counts `Clear` (Swiff's margin clear and the render-target
  clears: M6.15 to M6.17), `UpdateSurface` (fonts) and the managers' creations.
- `dragon-flyover` and `reload` pass, every scene capture pixel-identical to the same scripts at the
  start (run `20261203-011852-m614-census-head`); the menu captures differ only in the background
  movie's frame. The stored fly-over baseline predates the fog (M6.8), hence its large differences.
- `session` (the HUD's script) passed once in two (`session-2`): spawn, HUD, map, squad screen,
  scoreboard, commo rose, zoom, fire, underwater and the fight draw as at the start, differing
  only in game state (spawn spot, view, bot names). `spawn` failed all three times, as it does at
  the start: the known intermittent failure (no `[PLAY] alive=1` after the spawn screen; in some runs
  the round never starts and no bot spawns either), not a renderer change. The first `session` failed
  the same way.
- Afterwards the spawn failure was found and fixed in the input script (`hud-click`): the pointer's
  homing move and its move to the target came a few frames apart, inside one game tick with the frame
  cap off, and the game sums a tick's motion, so the pointer stayed in the corner and the click hit
  nothing (on the spawn point, or on DONE). The moves are now 100 ms apart. Run
  `20261203-020359-spawnfix`: `spawn` three times and `session` twice, all passing.
