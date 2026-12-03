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
- 2026-12-03: settled (decision 11): the light manager's start-up textures leave here, not in M6.17,
  since they share the texture manager's creation with the name tags' atlas and the light manager
  works on them with D3D9 and D3DX; render-target and depth textures through the texture manager
  log and refuse; Swiff's image files decoded natively.

### 2026-12-03 — census

From M6.15's final census (run `20261203-030255-m615-final`, `twod`, `menu-walk`, `session`,
`spawn`, `reload`), every texture the stand-in still made, by caller: Swiff's file loads (D3DX:
PNG, JPEG and the maps' DXT1/DXT5 DDS images, with D3DX's mip filtering), its upload slots (A8,
A8R8G8B8), the high-DPI font atlases, the movies' frames (`VideoTarget`, about 1 GB of locked frames
over `twod`), the name tags' atlas, blank row and icons (system memory) with their `UpdateSurface`
copies, the font's `_sys` pages and its glyph copies (`FontPorted::drawToTexture`), the light
manager's LUTs, small textures, normal cube and shadow targets, and one system-memory file load.

### 2026-12-03 — what was built

See the README's Code-made textures. In short:

- The graphics layer uploads a rectangle of a level (`Device::uploadRegion`; `upload` is now its
  whole-level case).
- `EngineTexture` holds a GPU texture or, for the system-memory pool, a CPU image
  (`cpuImage`); `textureLockImage` and `textureUnlockImage` replace the GPU-only lock arms, and
  `textureReleaseImage` releases either.
- `TextureManager::create2DOrVolumeTexture` and `createCubeTexture` moved (unchanged) into
  `RendDX9/TextureManagerCreate.inc`; the Vulkan build includes `Texture/TextureManagerCreate.inc`.
  The Vulkan file load fills a CPU image for the system-memory pool instead of calling the D3D9 load,
  which leaves the Vulkan build (`loadTextureFromFileD3D9`, `texture::logStandIn` gone).
- Seams whose D3D9 versions are the shipped statements: the font's glyph copies
  (`FontGlyphCopy.inc`), the name tags' `ntUpdateSurface`, Swiff's `swiffImageFromFile`,
  `swiffImageDescribe`, `swiffImageCreate` and `swiffImageLoad` (`Geom/SwiffRenderTextures.inc`),
  and `VideoTarget`'s texture bodies (`GeomMisc/MenuRend/VideoTarget.inc`).
- The light manager: four hooks in `Geom/XpLightManager.cpp` (no LUTs or small textures at
  construction, no LUT fill at a sun colour change, no normal cube at a sun direction change, no
  shadow resources).
- `Draw2D::Draw` lost `texture` and `texture2`; `bridge::texture`, the stand-in's texture classes,
  its GPU copies, `BF2_REND_VK_TEXTURE_CHECK` and its texture statistics are gone; its texture
  creations are refused and counted.
- Swiff's file loads now log a file they cannot decode (`[rend-vk] Swiff image ... not loaded`). The
  first run found six: `Scoreboard/Icons/icon_Faded.dds`, an 8-bit palettized DDS that D3DX expands,
  so the reader expands P8 and A8P8 through the palette as our D3DX layer does, and honours a DDS
  file's stated row pitch.
- The code-made textures' uploads are counted by kind and logged when the screen closes
  (`texture::logUploads`).

### 2026-12-03 — checks

- Census (runs `20261203-100235-m616-first`, then `20261203-100854-m616-standin` with the stand-in's
  textures removed): over `twod`, `menu-walk` and `session`, no texture creation, texture lock,
  `UpdateSurface` or `UpdateTexture` reaches the stand-in, and none of its refusal counters is hit.
- Captures: the intro movies and login page, every menu page (all within 6 of the baseline but the
  credits, 11.0, whose photos cycle; M6.15's final run had 10.8) and in `session` the spawn screen,
  HUD, map, scoreboard, squad screen, commo rose, scope and name tags (with their flag icons and
  distances) draw as in M6.15's final run; the scenes differ by the spawn spot and the bots, as
  between any two runs.
- Uploads over `session` (run `20261203-101420-m616-uploads`): 69 new images, 15.7 MB; 1467 copied
  regions (glyphs and name-tag rows), 4.8 MB; 54 movie frames, 15.8 MB; 5 unlocked levels, 5.0 MB:
  about 41 MB, where the stand-in uploaded 353 MB over 569 whole images in M6.15's run of the
  script.
- `twod`, `menu-walk` and `session` pass, validation clean; the D3D9 client (`linux-client`) builds.
  Not run: the MSVC gates (no Windows host here), `spawn`, `reload` and a fly-over (no path they reach
  changed beyond those `session` covers), the image readers on anything beyond what the menu loads (TGA and BMP
  only for downloaded server logos), and the paths that now log and refuse (render-target textures through the texture
  manager, the font's default-pool copy).
