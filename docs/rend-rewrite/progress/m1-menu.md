# M1: Menu on screen

Goal and done condition: see [PLAN.md](../PLAN.md).

Status: `[ ]` todo, `[~]` in progress, `[x]` done (commit), `~~struck~~` dropped.

## Tasks

- [ ] **M1.1 Menu draw census.** Before porting anything, find out which code draws the menu. The
  stand-in attributes each `DrawPrimitive`, `DrawPrimitiveUP`, `Clear`, `SetRenderTarget`,
  `StretchRect`, `UpdateSurface` and `GetRenderTargetData` call to its caller (return address
  resolved to a symbol), and logs the effect technique bound at each draw. Runs: intro videos, main
  menu, each menu page, options, the map list with previews, credits, and starting a map up to the
  loading screen. Result: a table of draw paths (owner file, technique, calls per frame, render
  target) in the notes, each one assigned to a task below. Tasks after M1.2 are revised if the
  census finds paths that are not listed here.
- [ ] **M1.2 Frame and passes.** The graphics layer records a frame's work between presents instead
  of drawing only at present. Command lists, render passes into the swapchain and into offscreen
  render targets, render-target layouts and their barriers, depth/stencil attachments (for Swiff
  masks), viewport and scissor. Pipelines from a description (shader pair, vertex layout, blend,
  depth/stencil, cull, target formats) with a cache, created up front. Our own enums for all of it,
  no Vulkan types above the layer. The M0 check triangle and mip blit go. The frame is driven by the
  renderer's existing begin-scene / present path (`RendDX9Draw.cpp`), with the engine's clear
  colour. The swapchain stays UNORM and the menu draws into it in gamma space (decision 2).
- [ ] **M1.3 Texture bridge.** Every texture the stand-in creates gets a `gfx::Texture` and a bindless
  index. Contents are uploaded when a lock is released, on `UpdateSurface`, and when D3DX fills a
  level. D3D formats map to `gfx::Format` (A8, L8, A8L8, A8R8G8B8, X8R8G8B8, R5G6B5, DXT1/3/5 at
  least; the census lists what the menu uses). Draw halves look a texture up by its D3D pointer
  through one function the stand-in exports, so no Vulkan type reaches the renderer image and no
  draw goes through D3D9. Render-target textures and surfaces get render-target usage, and
  `StretchRect`/`GetRenderTargetData` become GPU copies or readbacks. Loading code stays as it is
  (decision 1, with its known limits). The graphics layer gets per-view component swizzles for
  X8R8G8B8 (alpha forced to one), L8, A8L8 and A8. The lookup unwraps the forwarding layer's
  wrapper object to reach the stand-in's texture.
- [ ] **M1.4 2D draw helper.** The shared dynamic-geometry helper from the README, sized for the
  menu: vertices and indices from transient memory, a small set of pipelines (solid colour,
  textured with wrap or clamp and a texture matrix, alpha-only texture, glyphs, lines), the D3D9
  blend modes the menu sets, colour transform (multiply + add), and stencil masking. Shaders in
  `Shaders/ui.slang`, written from scratch.
- [ ] **M1.5 Swiff draw half.** Move SwiffRender's draw functions (style state, strip flush, fills,
  line strips, masks, begin/end display) into their own `Code/BF2/` file, a pure move with the D3D9
  build unchanged. Then write the Vulkan version on the helper: the `Shape`,
  `ShapeTextureWrap`, `ShapeTextureClamp`, `Line` and `TS0`-`TS3` technique paths, the per-texture
  technique map, colour transforms and masks. Menu shapes and bitmaps draw.
- [ ] **M1.6 Fonts.** The glyph cache in `FontSystem.cpp` (glyphs copied into cache textures with
  `UpdateSurface`/`StretchRect`) runs on the bridge's copies; `SwiffFont`'s glyph draw and the hi-DPI
  font texture draw through the helper. Menu text draws, including edit fields and selection.
- [ ] **M1.7 Menu quads and render targets.** `QuadDrawer`, `QuadOutputCache` (captured menu
  geometry in vertex buffers), `MemeTexture` (menu textures, map previews, canvas editing),
  `FSQuadDrawer` and `OverlayTexture`, as far as the census shows the menu uses them. Render-to-
  texture works and map previews show in the map list.
- [ ] **M1.8 Intro videos.** `Video.cpp` and `FSMoviePlayer.cpp`: each decoded Bink frame is uploaded
  into a texture (dynamic, through transient staging) and drawn full screen. Skipping with a key
  and `--skip-intros` both leave a clean frame. A video that cannot be decoded is skipped with a
  log line.
- [ ] **M1.9 Loading screen.** `LoadingScreen.cpp` and the HUD loading screen draw while a map loads,
  so M2 starts with a visible load. The map itself does not draw (M2).
- [ ] **M1.10 Close.** A scripted walk through the menu (input script: every main menu page,
  options, the map list, credits, back, quit through the Quit button), validation-clean with
  synchronization validation; screenshots of each page beside the D3D9 flavour's in the notes
  (to show nothing is missing, not for parity); the stand-in's call summary with no menu draw left
  in it; the D3D9 flavour still builds; the summary written.

## Decisions

Owner decisions, 2026-11-27 (also in the README's decisions):

1. **Texture bridge, not a new texture manager (M1.3).** The stand-in mirrors its textures to the
   GPU; `TextureManager` and the D3DX loaders stay as they are. Replacing `TextureManager` alone
   would not cover the menu: Swiff, fonts and video create their textures without it. Whether
   `TextureManager` moves onto `gfx::Texture` directly is decided in M2, once map loads show the
   real memory and streaming costs; the bridge keeps serving D3DX-created textures either way.
   Draws never go through D3D9, so the bridge is not a translation layer. Known limits:
   - Every texture exists twice, the stand-in's CPU copy and the GPU copy, because D3D9 lets code
     lock and read a texture again. Harmless for the menu; for maps it is a cost to measure in M2
     (one remedy: drop the CPU copy of managed textures after upload, read back on a later lock).
   - Uploads are submitted before the frame. A draw that uses a texture before it is changed in the
     same frame sees the new contents, where D3D9 shows the old ones. Expected to be harmless in
     the menu (video is filled before it draws, new glyphs land in empty cache space). Recording
     copies inline in the frame's command list fixes it if a case turns up.
2. **UNORM swapchain; the menu is drawn in gamma space as authored (M1.2).** No sRGB views and no
   colour conversion. This is also the last step of the frame M4 is expected to build: the scene in
   a linear HDR target, tonemapped into the swapchain, the UI drawn over it in gamma space. An
   offscreen HDR target can be added under the menu when a map first draws (M2) or in M4; HDR
   display output is M4 or later.

## Open questions

Decide during M1:

1. **Videos: play or skip.** The done condition allows either. Recommendation: play them
   (M1.8). The Bink decoder is already in the tree, and per-frame texture uploads are a path M2
   and the HUD need anyway.
2. **Device reset and mode changes.** `Reset` from the video options menu, minimise and alt-tab are
   in M5 ("video options work"). Recommendation: M1 only makes sure a `Reset` does not break the
   frame; resolution changes stay unchecked until M5.

## Notes

Newest first. Tag each entry with the task ID.

### 2026-11-27 — M1 plan

Starting points, from reading the source (nothing run yet; M1.1 checks it):

- `ISwiffRender` is API-neutral (M0.1). Its implementation, `Geom/SwiffRender.cpp` (3.2k lines),
  binds an effect with nine techniques (`TS0`-`TS3`, `Shape`, `ShapeTextureWrap`,
  `ShapeTextureClamp`, `Line`) and draws through `DrawPrimitiveUP`. Its textures come from
  `D3DXCreateTextureFromFileInMemory` and `D3DXCreateTexture` (A8 for alpha uploads).
- Fonts: `GeomMisc/FontSystem/` (`FontSystem.cpp`, `SwiffFont.cpp`, 3.9k lines together) copy
  glyphs into cache textures with `UpdateSurface` and `StretchRect`; the hi-DPI path creates its
  own A8R8G8B8 texture.
- Menu quads and render targets: `GeomMisc/MenuRend/` (`QuadDrawer`, `QuadOutputCache`,
  `MemeTexture`, `Video`, `FSMoviePlayer`), plus `FSQuadDrawer.cpp` and `OverlayTexture.cpp`.
  `QuadOutputCache` draws through the buffer manager and `DrawIndexedPrimitive`.
- The one `GetRenderTargetData` in the M0.3 summary comes from `RendDX9Init.cpp` or
  `TextureManager.cpp`; M1.1 says which.
- On Linux, D3DX is the CPU implementation in `Platform/Gfx/Metal/D3DX*.cpp`, so texture loading
  already works against the stand-in's CPU resources. That is what makes the bridge (decision 1)
  cheap. `TextureManager` creates its textures with `CreateTexture`, `CreateCubeTexture` and
  `CreateVolumeTexture` and fills them through `LockRect` from its own DDS reader; engine code holds
  `EngineTexture`, which wraps an `IDirect3DBaseTexture9*` (98 files name it, and `Geom/` and
  `GeomMisc/` have 44 `LockRect` sites).
- M0.3's counts for a 30 s menu run (2761 frames): about 19 `DrawPrimitive` and 13
  `DrawPrimitiveUP` per frame and two `Clear`s. Draw volume is not a concern in M1.
