# M0: Foundations

Goal and done condition: see [PLAN.md](../PLAN.md).

Status: `[ ]` todo, `[~]` in progress, `[x]` done (commit), `~~struck~~` dropped.

## Tasks

- [ ] **M0.1 Boundary spike.** Trace two paths end to end and write down what crosses the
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
- [ ] **M0.2 New renderer flavour.** A build option that selects the new draw layer for the
  renderer image, on the `linux-client` preset. `RendDX9` keeps building from the same tree. The
  mechanism (separate image or a flavour of the same one) is chosen after M0.1. Write the build
  and run section of the README.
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

<!-- Example:
### 2026-12-01 — M0.1
What was found, what was decided, what is open.
-->
