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
