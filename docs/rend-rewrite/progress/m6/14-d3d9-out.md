# M6.14 D3D9 out

Status: see the [index](../m6-retail-finish.md). After M6.3, M6.10.

## Scope

No Direct3D 9 in the Vulkan build (PLAN.md, M6.1's removal table).

- The 2D halves set their own shader parameters; code-made textures (Swiff, fonts, video, name tags,
  `create2DOrVolumeTexture`, `createCubeTexture`) are `gfx::Texture`s; the dynamic buffers the 2D
  halves write are the graphics layer's.
- The light manager's D3D9 resources, the render-path targets, the frame-latency queries, the
  start-up probe and the frame capture moved to the graphics layer or out.
- `BF2_REND_VK_REPLACED` lists the draw layer (M6.1's table), D3DX is gone, and the client links
  without the stand-in and the texture bridge; the debug drawers draw through `Draw2D` or refuse.

## Done when

The Vulkan build links without the D3D9 stand-in, every script passes, and the D3D9 flavour still
builds.

## Notes

- 2026-12-02 (M6.10): `RendDX9/PostProductionFrameWork.cpp` is already in `BF2_REND_VK_REPLACED`;
  the Vulkan build's post-production object is `Adapter/PostProduction.cpp`, which still calls the
  `TextureManager` for the noise-texture name and the night-vision gradient (not drawn).
