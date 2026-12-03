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
