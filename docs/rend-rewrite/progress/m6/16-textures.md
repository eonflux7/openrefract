# M6.16 Code-made textures

Status: see the [index](../m6-retail-finish.md). After M6.14.

Today every texture the code makes is a stand-in texture mirrored to the GPU through the texture
bridge (`bridge::texture`; M6.1 counted 610 images and 355 MB uploaded in one session).

## Scope

Every texture the Vulkan build makes is a `gfx::Texture`.

- The text the HUD and the name tags draw into textures (`FontPorted::drawToTexture`,
  `NameTagRenderer::bufferItem`, today `UpdateSurface`), Swiff's bitmaps and fonts, the video frames,
  `create2DOrVolumeTexture` and `createCubeTexture`: made and updated through `gfx` uploads.
- The engine's texture object (`RendDX9/Texture.cpp`) holds a `gfx::Texture` in the Vulkan build and
  no D3D9 texture; `TextureManager`'s file loads already make `gfx::Texture`s
  (`Texture/TextureManagerLoad.inc`), and its draw-layer parts leave the build.
- `Draw2D::texture` and `texture2` (the D3D9 pointers) go; draws name a `gfx::Texture`.
- `bridge::texture` and the stand-in's mirror go (README, "Texture bridge", rewritten).

## Done when

No texture reaches the stand-in; the menu, HUD, name tags and a movie draw as before, and the
session's uploads are counted in the notes.

## Notes

- 2026-12-03: planned (decision 9).
- 2026-12-02 (M6.10, moved from the old removal task): the Vulkan build's post-production object
  (`Adapter/PostProduction.cpp`) still calls the `TextureManager` for the noise texture's name and the
  night-vision gradient (not drawn).
