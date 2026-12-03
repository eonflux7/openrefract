# M1: Menu on screen

Goal and done condition: see [PLAN.md](../PLAN.md).

Status: `[ ]` todo, `[~]` in progress, `[x]` done (commit), `~~struck~~` dropped.

## Tasks

- [x] **M1.1 Menu draw census.** Done: see the notes below. Before porting anything, find out which code draws the menu. The
  stand-in attributes each `DrawPrimitive`, `DrawPrimitiveUP`, `Clear`, `SetRenderTarget`,
  `StretchRect`, `UpdateSurface` and `GetRenderTargetData` call to its caller (return address
  resolved to a symbol), and logs the effect technique bound at each draw. Runs: intro videos, main
  menu, each menu page, options, the map list with previews, credits, and starting a map up to the
  loading screen. Result: a table of draw paths (owner file, technique, calls per frame, render
  target) in the notes, each one assigned to a task below. Tasks after M1.2 are revised if the
  census finds paths that are not listed here.
- [x] **M1.2 Frame and passes.** Done: see the notes below. The graphics layer records a frame's work between presents instead
  of drawing only at present. Command lists, render passes into the swapchain and into offscreen
  render targets, render-target layouts and their barriers, depth/stencil attachments (for Swiff
  masks), viewport and scissor. Pipelines from a description (shader pair, vertex layout, blend,
  depth/stencil, cull, target formats) with a cache, created up front. Our own enums for all of it,
  no Vulkan types above the layer. The M0 check triangle and mip blit go. The frame is driven by the
  renderer's existing begin-scene / present path (`RendDX9Draw.cpp`), with the engine's clear
  colour. The swapchain stays UNORM and the menu draws into it in gamma space (decision 2).
- [x] **M1.3 Texture bridge.** Done: see the notes below. Every texture the stand-in creates gets a `gfx::Texture` and a bindless
  index. Contents are uploaded when a lock is released, on `UpdateSurface`, and when D3DX fills a
  level. D3D formats map to `gfx::Format` (A8, L8, A8L8, A8R8G8B8, X8R8G8B8, R5G6B5, DXT1/3/5 at
  least; the census lists what the menu uses). M1.2 left the pieces for the copies: render-target
  usage and passes on any texture, `CommandList::copyToBuffer`, and `Device::finish` for a
  readback in the middle of a frame (the back buffer already reads back this way). Draw halves look a texture up by its D3D pointer
  through one function the stand-in exports, so no Vulkan type reaches the renderer image and no
  draw goes through D3D9. Render-target textures and surfaces get render-target usage, and
  `StretchRect`/`GetRenderTargetData` become GPU copies or readbacks. Loading code stays as it is
  (decision 1, with its known limits). The graphics layer gets per-view component swizzles for
  X8R8G8B8 (alpha forced to one), L8, A8L8 and A8. The lookup unwraps the forwarding layer's
  wrapper object to reach the stand-in's texture.
- [x] **M1.4 2D draw helper.** Done: see the notes below. The shared dynamic-geometry helper from the README, sized for the
  menu: vertices and indices from transient memory, a small set of pipelines (solid colour,
  textured with wrap or clamp and a texture matrix, alpha-only texture, glyphs, lines), the D3D9
  blend modes the menu sets, colour transform (multiply + add), and stencil masking. Shaders in
  `Shaders/ui.slang`, written from scratch.
- [x] **M1.5 Swiff draw half.** Done: see the notes below. Move SwiffRender's draw functions (style state, strip flush, fills,
  line strips, masks, begin/end display) into their own `Code/BF2/` file, a pure move with the D3D9
  build unchanged. Then write the Vulkan version on the helper: the `Shape`,
  `ShapeTextureWrap`, `ShapeTextureClamp`, `Line` and `TS0`-`TS3` technique paths, the per-texture
  technique map, colour transforms and masks. Menu shapes and bitmaps draw. The census reached
  `Shape`, `ShapeTextureWrap`, `ShapeTextureClamp` and `Line` (masks through the stencil);
  `TS0`-`TS3` were not reached and stay logged and skipped until something draws with them.
- [x] **M1.6 Fonts.** Done: see the notes below. `FontRenderer` (`SwiffFont.cpp`) draws all menu text with
  `mods/xpack/Shaders/Font` and its techniques `Regular`, `RegularScaled` (above unit scale, so
  everything at 1280x800) and `SelectionQuad`; this draw half moves to the helper. Menu text
  draws, including edit fields and selection. Revised by the census: no glyph-cache copy
  (`UpdateSurface`/`StretchRect` from `FontSystem.cpp`) happened in the walk, so the cache only
  needs the bridge's uploads; if a copy turns up, it goes through the bridge's GPU copies.
- ~~**M1.7 Menu quads and render targets.**~~ Dropped by the census: none of these drew in the menu, and map previews are Swiff `ShapeTextureClamp` fills; they move to the HUD (M5). `QuadDrawer`, `QuadOutputCache` (captured menu
  geometry in vertex buffers), `MemeTexture` (menu textures, map previews, canvas editing),
  `FSQuadDrawer` and `OverlayTexture`, as far as the census shows the menu uses them. Render-to-
  texture works and map previews show in the map list.
- [x] **M1.8 Intro videos.** Done: see the notes below. `Video.cpp` and `FSMoviePlayer.cpp`: each decoded Bink frame is uploaded
  into a texture (dynamic, through transient staging) and drawn full screen (decision 3).
  Skipping with a key and `--skip-intros` both leave a clean frame. A video that cannot be decoded
  is skipped with a log line. The menu's background movie (`menu.bik`) is not this path: it is a
  Swiff movie fill whose texture `Video.cpp` locks and fills every frame (dynamic X8R8G8B8), so
  it draws once M1.3 uploads it and M1.5 draws the fill. The census ran with `--skip-intros`, so
  the intro path is censused when this task starts.
- ~~**M1.9 Loading screen.**~~ Dropped by the census: the loading and loaded-map screens drew only Swiff and font paths, and `LoadingScreen.cpp` drew nothing; M1.10's walk checks them. `LoadingScreen.cpp` and the HUD loading screen draw while a map loads,
  so M2 starts with a visible load. The map itself does not draw (M2).
- [x] **M1.10 Close.** Done: see the summary and notes below. A scripted walk through the menu (`tools/rendvk/menu-walk.txt`: every main
  menu page, options, the map list, credits, a single-player start to the loading and loaded-map
  screens, then quit through the Quit button), validation-clean with
  synchronization validation; screenshots of each page beside the D3D9 flavour's in the notes
  (to show nothing is missing, not for parity); the stand-in's call summary with no menu draw left
  in it; one `Reset` leaves the frame drawing (decision 4); the D3D9 flavour still builds; the
  summary written.

## Decisions

Owner decisions, 2026-11-27 (1 and 2 also in the README's decisions):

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
3. **Intro videos play (M1.8).** The done condition allows skipping them, but the Bink decoder is
   already in the tree, and per-frame texture uploads are a path M2 and the HUD need anyway.
4. **Device reset and mode changes stay in M5.** M1 only makes sure a `Reset` does not break the
   frame. Resolution changes from the video options menu, minimise and alt-tab stay unchecked until
   M5 ("video options work").

## Summary

M1 is done: the menu, its text, bitmaps, map previews and background movie, the loading and
loaded-map screens and the intro movies draw through the Vulkan layer, validation-clean with
synchronization validation, and nothing in them goes through D3D9.

What was learned and what it changes:

- The menu is three draw halves only: Swiff (`flushStrip`, `sr_drawLineStrip`), fonts
  (`FontRenderer::flush`, `drawSelection`) and the intro movie (`FSMoviePlayer::drawFrame`). The
  census (M1.1) dropped the menu quads, render targets and the loading screen (M1.7, M1.9); they
  come back with the HUD in M5 if anything draws through them.
- The porting pattern held for all three: a pure move into an `.inc` (object compared), then a
  Vulkan `.inc` that keeps the body and swaps only the draw call, after `stateManagerPreDrawApply`,
  with parameters read back from the effect. Two rules came out of it: the deferred states must be
  applied before reading the draw state (M1.5), and vertices that live in a D3D9 vertex buffer are
  read back from it, not from the current lock, because callers reuse vertices across frames (M1.6).
- The texture bridge (decision 1) covered every texture the menu and the intros use, including the
  per-frame Bink uploads, without touching the loaders. Its limits are unchanged and now matter
  for M2: textures exist twice, and uploads happen before the frame.
- Engine arithmetic depends on the x87 precision Direct3D 9 sets at device creation (M1.5); the
  stand-in now sets it. Any future replacement of the stand-in must keep doing so.
- The 2D helper's single shader and vertex format were enough for Swiff, fonts and video. It has
  no fans (the movie converts its quad) and draws at depth 0; both are fine for 2D.

## Notes

Newest first. Tag each entry with the task ID.

### 2026-11-27 — M1.10 done

Checked on the final M1 binaries (`out/build/rend-vk`, `out/build/linux-client`), 1280x800,
copied profile state, warm effect cache:

- Full walk (`tools/rendvk/menu-walk.txt` with the quit tail from the M1.3 run notes),
  `--skip-intros`, synchronization validation, `BF2_REND_VK_TEXTURE_CHECK=1`: all 19 captures,
  8930 presents, the device destroyed with 0 validation errors and 0 warnings, 7571 uploads read
  back identical, 353648 bindings all of textures with a GPU copy, no pipeline made after the
  first present.
- Captures beside the D3D9 flavour's from the same script: [m1/menu-walk.jpg](m1/menu-walk.jpg)
  (D3D9 left, Vulkan right). 17 of the 19 differ in at most one pixel by more than 24 levels; the
  credits scroll and the load progress are at other frames in the two runs. The intro movies are in [m1/intros.jpg](m1/intros.jpg) (M1.8 run).
- Call summary: a census of the walk up to the loaded-map screen
  (`BF2_REND_VK_CENSUS`, `census.py --group`) has no D3D9 draw left in any phase but the startup
  multisample probe's one `DrawPrimitiveUP` (`rendererRenderProbe`, M1.1; it matters with
  anti-aliasing, M4). The full walk's skipped `DrawPrimitive` (9142) and `DrawIndexedPrimitive`
  (82738) are all from inside the game after the first Escape: the 3D scene (M2, M3) and the HUD
  (M5).
- Reset: the startup `Reset` happens in every run and the frame keeps drawing after it.
- Both flavours build.

Not checked (carried to later milestones): mode changes, minimise and alt-tab (M5, decision 4);
the in-game HUD's Swiff and text beyond the Escape menu (M5); TS0-TS3, glyph-cache copies and
point lists (logged if they turn up); an undecodable movie (M1.8).

### 2026-11-27 — M1.8 done

The intro movies play through Vulkan.

- Census of the intro path (read from the source and checked by the run below): one draw,
  `FSMoviePlayer::drawFrame` (`GeomMisc/MenuRend/FSMoviePlayer.cpp`), a 4-vertex triangle fan
  with `mods/xpack/Shaders/LoadingScreen`, technique `Screen` (the vertex position as it is, the
  texture modulated by the vertex colour, alpha from the vertex colour, no blending, linear and
  wrapping). `Video.cpp` decodes each Bink frame into its dynamic X8R8G8B8 texture through a lock;
  the texture bridge uploads it when the draw looks it up, so no new upload path was needed.
- Move: `drawFrame` moved unchanged into `GeomMisc/MenuRend/FSMoviePlayerDraw.inc`, included in
  place; the renderer-image object has the same instructions at the same offsets and the same
  `.rodata` (only debug line information differs).
- Vulkan half (`Code/RendVk/Movie/FSMoviePlayerDraw.inc`): the shipped body with the pass recorded
  through the helper after `stateManagerPreDrawApply`. The quad is read back from its vertex buffer
  through a read-only lock, and the fan is drawn as the strip 0, 1, 3, 2: the helper has no fans.
  The texture is read back from the effect. Other techniques are logged once and skipped.
- Skipping: the engine's movie loop (`BF2Engine.cpp`) skips only flag 0 movies on Escape
  (`intro.bik`, `welcome.bik`); EA, DICE and legal always play to the end, as shipped.

Checked, 1280x800, copied profile state, warm effect cache, synchronization validation, no
`--skip-intros` (`walk-intro`: a frame of EA, DICE and legal, Escape during intro and during
welcome, the login page, then Quit and YES): every movie opened and closed, 2559 presents, 0
validation errors and 0 warnings, and the stand-in skipped no draw but the startup multisample
probe. The seven captures match the D3D9 flavour's from the same script in every pixel, except
the EA frame, which the two runs captured four presents apart. `--skip-intros` runs (M1.6) start
on a clean menu frame. The D3D9 flavour builds.

Not checked: a movie that cannot be decoded. `Video::open` logs the failure, `FSMoviePlayer::load`
returns false and the engine releases the player and goes on to the next movie, so nothing draws
on that path; it was not run.

### 2026-11-27 — M1.6 done

Menu text, edit fields and the selection highlight draw through Vulkan; nothing in the menu is
skipped any more.

- Move: `FontRenderer::flush` and `FontRenderer::drawSelection`, the only font functions that
  draw, moved unchanged into `GeomMisc/FontSystem/FontRendererDraw.inc`, included by
  `SwiffFont.cpp` after the class. The renderer-image object of `SwiffFont.cpp` before and after
  has the same instructions, symbols and `.rodata`; it is not byte-identical, because `flush` now
  sits before `init` instead of after `setTechnique`, which moves branch offsets and changes the
  alignment padding (`nop` forms) inside other functions. `FontSystem.cpp` draws nothing.
- Vulkan half (`Code/RendVk/Font/FontRendererDraw.inc`): the shipped bodies, with the pass
  recorded through the helper after `stateManagerPreDrawApply`. The technique, the texture and
  `TRANSFORM`/`DIFFUSE` are read back from the effect. `Regular` and `RegularScaled` are
  `PSRegular(Scaled)` from `Font.fx` (texture times vertex colour, clamped, point or linear, no
  mips; positions as they are); `SelectionQuad` is the position through `WorldView` in the
  effect's `DIFFUSE` (fixed function). Other techniques are logged once and skipped; none was
  reached.
- The vertices are read back from the vertex buffer the draw would have used, through a
  read-only lock (`vertexBufferLock`, `D3DLOCK_READONLY`), not taken from the current lock: a
  text object drawn at the same place as before only advances the counters
  (`SwiffFontObject::drawRun`), so a run can be made of vertices written frames earlier. The
  stand-in's buffers keep their contents across locks, so this reads what D3D9 would draw.
  `FontVertex` is the helper's vertex (checked by a `static_assert`) and is passed as it is.
- Font.fx puts the glyphs at depth 0.5; the helper always draws at depth 0. It only matters with
  a depth test, which no menu draw had (the captures match).

Checked, 1280x800, `--skip-intros`, copied profile state, warm effect cache:

- Full walk with Escape, Escape, Quit, YES from the loaded map, synchronization validation and
  `BF2_REND_VK_TEXTURE_CHECK=1`: 8921 presents, 0 validation errors and 0 warnings, 7566 uploads
  read back identical, 353293 bindings all with a GPU copy. The 9195 `DrawPrimitive` and 83210
  `DrawIndexedPrimitive` still skipped all come from the game after the first Escape (3D scene
  and HUD, M2 and M5): a menu-only run skips none.
- The 19 captures against the D3D9 flavour's from the same script: login, main, the three
  multiplayer pages, single player and the loaded-map screen differ in no pixel (by more than 24
  levels); the rest differ only where the background movie, the credits scroll or the load
  progress is at another frame. Text matches everywhere.
- Selection and typing (`walk-select`: drag over the Create Local page's server name, type into
  the password field, Shift+Left three times, then quit): the three captures match the D3D9
  flavour's to within one level in the field area; `SelectionQuad` draws.
- 800x600 (`--width 800 --height 600`, unit scale, so `Regular` with point sampling): login,
  main and single player match the D3D9 flavour's in every pixel.
- The D3D9 flavour (`out/build/linux-client`) builds.

Not checked: a glyph-cache copy (`UpdateSurface`/`StretchRect` in `FontSystem.cpp`; still none
in any walk), the hi-DPI font texture at other window sizes, and text in the in-game HUD.

### 2026-11-27 — M1.4 and M1.5 done

Menu shapes, lines, textured fills, map previews, the background movie and masks draw through
Vulkan; text does not yet (M1.6).

- M1.4, helper (`Code/RendVk/Draw2D/`, `Shaders/ui.slang`): one vertex format (the font vertex:
  float3 position, D3DCOLOR, float2 UV), one shader with flags (vertex or constant colour,
  texture, texgen from the position, Swiff's selector mix), a D3D9 matrix with the move to
  Vulkan clip space and D3D9 pixel centres folded in, and D3D9's alpha test, all in 128 bytes of
  push constants. Blend, colour writes, depth/stencil (two-sided too), cull, blend factor and alpha
  test come from the D3D9 render states the stand-in holds (`bridge::DrawState`), normalised so
  equal behaviour gives equal pipelines. The menu's 12 pipelines are made when the device is
  created (`rendvk_prepare_pipelines`, a weak hook the stand-in calls). The plan's separate
  colour-transform term is not needed: Swiff bakes its cxform into the colours on the CPU. Alpha-only
  and luminance textures come from the M1.3 swizzles.
- Stand-in: it now starts (and resets) with D3D9's default render states; it had zeros (colour
  writes off, among others). `shaderDemoteToHelperInvocation` is enabled: Slang lowers `discard`
  to it.
- M1.5, move: `flushStrip` and `sr_drawLineStrip` (the only Swiff functions that draw) moved
  unchanged into `Geom/SwiffRenderDraw.inc`, included by `SwiffRender.cpp` in place; they use the
  unit's private types. The renderer-image object of `SwiffRender.cpp` compiled before and after
  the move is identical (disassembly and `.rodata`). The Vulkan build includes
  `Code/RendVk/Swiff/SwiffRenderDraw.inc` instead: the same bodies with each pass drawn by the
  helper, after `stateManagerPreDrawApply` (without it the state manager's deferred states arrive a
  draw late: masks failed and stale cull and depth states made extra pipelines), with the
  technique and parameters read back from the effect. TS0-TS3 are logged once and skipped; none
  was reached.
- Found on the way: Direct3D 9's `CreateDevice` without `D3DCREATE_FPU_PRESERVE` sets the x87 to
  single precision, and DXVK does too; the stand-in did not, so the Vulkan client computed at
  extended precision (Swiff's viewport came out 799 rows high instead of 800, one of many such
  results). The stand-in now sets the control word as D3D9 does.

Checked: full walk with Escape, Escape, Quit, YES from the loaded map, synchronization
validation on: 8913 presents, 0 errors, 0 warnings, no pipeline made after the first present.
All 22 captures compared with the D3D9 flavour's: everything but text matches; edges sampled down
three columns land on the same rows. The D3D9 flavour builds.

Not checked: the renderer's draw-statistics counters (the Vulkan half does not count), TS0-TS3,
the in-game HUD's Swiff beyond the Escape menu, point lists and fans in the helper.

### 2026-11-27 — M1.3 done

Every texture the stand-in creates has a GPU copy where it can, and render targets live on the GPU.
Nothing samples them yet; M1.4 and M1.5 do.

- Graphics layer: `TextureDesc::swizzle` (our own `Component`/`Swizzle`, for the sampled view
  only), `Format::b4g4r4a4Unorm` (A4R4G4B4 through a swizzle, as the format Vulkan guarantees), and
  `CommandList::blit` (a rectangle of a texture or the swapchain into another, scaled, for
  `StretchRect`). A start-up swizzle check (`Gfx/Check.cpp`) samples one-texel X8R8G8B8, L8, A8L8,
  A8 and A4R4G4B4 textures through their swizzles, blits the result to twice its size and reads it
  back.
- Stand-in (`D3D9Off.cpp`): each texture's images and its `gfx::Texture` form a `Mirror`. Default
  and managed pool textures with a GPU format get one; system-memory and scratch textures stay on
  the CPU. A lock without `D3DLOCK_READONLY` marks its image changed at unlock (that is how the
  D3DX loaders fill levels), as do `UpdateSurface`, `UpdateTexture` (CPU copies) and
  `AddDirtyRect`. Changed images are uploaded whole when a draw half looks the texture up and
  before every present, not at each unlock: a glyph cache or video texture locked several times in
  a frame is uploaded once.
- Render targets: render-target textures (level 0) and `CreateRenderTarget` surfaces are pass
  targets now, with sampled, colour-target and copy-source usage. `StretchRect` is a GPU blit,
  `GetRenderTargetData` and a lock of a render target read back through `Device::finish`.
  `ColorFill` stays skipped, multisampled targets get one sample, and passes on a lower mip level
  or a cube face are counted and skipped.
- `bridge::texture(const void*)` (`Bridge.h`) takes the renderer's `IDirect3DBaseTexture9` pointer,
  unwraps it with the forwarding layer's own `bf2fwd::Real_IDirect3DBaseTexture9` (the function its
  generated `SetTexture` calls on every binding), uploads what changed and returns the handle.
  Nothing calls it yet.
- Formats mapped: A8R8G8B8, X8R8G8B8, A8B8G8R8, X8B8G8R8, R5G6B5, A1R5G5B5, X1R5G5B5,
  A4R4G4B4, X4R4G4B4, A2B10G10R10, L8, A8, A8L8, DXT1-5, ATI1, and the 16- and 32-bit float
  formats. Not mapped (logged once per format, the texture stays on the CPU): ATI2 (its channel
  order against BC5 is unchecked), L16, G16R16, A16B16G16R16, bump-map formats and depth textures.
  None of them was created in the walk.

Formats the walk created (menu, Dalian Plant loaded, Escape into the game and quit), counted by
the stand-in: DXT1 474 and 2 cubes, DXT5 312, A8R8G8B8 98 and a cube, R5G6B5 31 and a volume,
A4R4G4B4 25, DXT3 10, R16F 6 (render targets), X8R8G8B8 3 and a cube. The menu alone (login, main,
single player, quit): A8R8G8B8 85, A4R4G4B4 25, DXT5 22, DXT1 6, R16F 6, X8R8G8B8 3, DXT3 1. Ten
were in the system-memory pool; every other one got a GPU copy.

Checked:

- `bf2_client` builds in `out/build/rend-vk` without warnings from the changed files.
- The swizzle check passes at every start.
- Full walk (`tools/rendvk/menu-walk.txt` plus Escape, Escape, Quit, YES from the loaded map; the
  copy is in the run notes below), `--skip-intros`, 1280x800, copied profile state, warm effect
  cache, `BF2_REND_VK_TEXTURE_CHECK=1`, synchronization validation on: 7586 uploads (907 MB)
  read back identical to the CPU images, including the cube and volume textures; 357207 texture
  bindings, all of textures with a GPU copy; 8932 presents; the device destroyed with 0
  validation errors and 0 warnings and nothing left alive. All 22 captures were written. The
  menu-only walk gave 589 uploads, 0 differences, 17882 bindings with a GPU copy.
- Copies seen: two `UpdateSurface` at the startup `Reset` (`TextureManager::reupload`), 49 more
  in the game; the startup probe's `StretchRect` from the back buffer and its
  `GetRenderTargetData`, as a blit and a readback; 374 passes on render targets (the probe, the
  shadow map, and in-game targets once Escape entered the game).

Run notes: the walk's quit from the loaded-map screen is `key escape`, wait 4 s, `key escape`,
wait 3 s, `click 1083 19`, wait 2 s, `click 692 406` (the first Escape enters the game, the second
opens the menu bar); found on the D3D9 flavour, where the captures show the screens.

Not checked: `UpdateTexture`, a lock of a render target, `StretchRect` into the swapchain or
between textures, and the blit of formats other than RGBA8 (none happened in the walk;
`UpdateTexture` and the blits stay as written until something uses them). The upload limit of
decision 1 holds: an image changed after a draw in the same frame shows the new contents. The
D3D9 flavour was not rebuilt: no file it compiles changed.

### 2026-11-27 — M1.2 done

The frame is recorded between presents and driven by the renderer's own D3D9 calls; the check
triangle and mip blit are gone.

- Graphics layer (`Gfx/`): `Device::beginFrame` opens the frame's command list, `present` submits
  it after the uploads and presents. `CommandList` (`Device.h`) has passes into the swapchain or
  any texture made with `colorTarget`/`depthTarget`, with load operations, in-pass clears with
  rectangles, viewport, scissor, pipelines, push constants, stencil reference and masks, blend
  constants, vertex and index buffers, draws and texture-to-buffer copies. Pass and pipeline
  descriptions, blend, depth/stencil and vertex formats are our own enums in `Gfx/Commands.h`.
- Layouts: each texture records its layout; a sampled texture is back in the shader-read layout
  after every pass and copy, so anything not attached to the open pass can be sampled. Barriers
  are whole-texture and conservative (all earlier commands to all later ones); the menu does
  not need finer ones. The swapchain image is acquired by the first pass that draws into it, so a
  frame that draws only offscreen does not wait for the display, and while the window has no
  area those passes are skipped.
- Pipelines (`Gfx/Pipelines.cpp`): made from a description (module and entry points, vertex
  layout, topology, cull, blend per target, depth/stencil, target formats), cached by
  description, one layout for all (bindless table plus 128 bytes of push constants). Viewport,
  scissor, stencil reference and masks and blend constants are dynamic. The shader pack stays
  loaded; a pipeline made after the first present is logged.
- Resources destroyed while a frame is recorded wait for that frame's submission (their serial
  is filled in when it is submitted); before this, a texture destroyed mid-frame could have been
  freed while the frame still used it.
- Start-up check (`Gfx/Check.cpp`, `Shaders/check.slang`): two 16x16 passes through the public
  API, a stencil mask, an in-pass clear, a sampled render target, a scissored alpha blend and a
  D3DCOLOR vertex attribute, read back and compared texel by texel. It replaced the check triangle
  and found one wrong expectation of mine on its first run (blend alpha factors), so it does look.
- Stand-in: `BeginScene` starts the frame, `Clear` opens a pass on the bound back buffer and
  depth surface (a whole-target clear becomes the load operation, anything else an in-pass clear
  cut to the viewport, the rectangles and the scissor, as D3D9 does), `EndScene`, target changes
  and `Reset` end the pass, `Present` presents. Depth surfaces get GPU textures (D24S8, D32FS8
  where the GPU lacks it; D16, D32). Render targets other than the back buffer have no GPU
  texture yet (M1.3): a pass on one is counted and skipped; the startup probe and the shadow map
  were the only ones (4 in a menu run).
- `D3D9Off/Bridge.h`, for the draw halves: the device, and the frame's command list with a pass
  on the D3D9 targets bound now and the D3D9 viewport and scissor. Nothing calls it yet (M1.4).
- Captures: locking the back buffer finishes the frame so far (`Device::finish`: submit, wait,
  keep recording in the same frame) and copies the swapchain image into it, so the linux capture
  hook and `renderer.dumpScreen` show what Vulkan drew. The swapchain gets transfer-source usage
  where the surface allows it.

Checked:

- `bf2_client` builds in `out/build/rend-vk` without warnings from the changed files.
- Full menu walk (`tools/rendvk/menu-walk.txt`, `--skip-intros`, 1280x800, copied profile
  state, 220 s): all 19 captures written; every menu page shows the engine's clear colour
  0x666666 inside the 1066x800 menu area and black Swiff margin clears at x < 107 and x >= 1173;
  loading and loaded-map screens clear to 0x999999. No validation message in the run.
- A throwaway run with the margin clears tinted (not committed) captured them in that colour
  with the edges at exactly x = 107 and 1173, so rectangle clears and the readback are real.
- Quit through the menu (Quit at 1083,19, YES at 692,406): the device is destroyed after 947
  presents with 0 validation errors and 0 warnings and no resources left alive; the same with
  synchronization validation on (`VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true`,
  `..._SYNCVAL_FULL_VALIDATION=true`). The startup `Reset` happens in every run and frames keep
  presenting after it.

Not checked: minimising or resizing the window (swapchain rebuild mid-frame), a surface without
B8G8R8A8/R8G8B8A8 UNORM (the device now refuses to start there), a back buffer whose size
differs from the window. The D3D9 flavour was not rebuilt: no file it compiles changed.

### 2026-11-27 — M1.1 done

Who draws the menu, from a census of the Vulkan build walking the whole menu.

- Census mode in the stand-in (`D3D9Off/Census.{h,cpp}`, `BF2_REND_VK_CENSUS=<file>`): each draw,
  clear, copy and render-target change is recorded with its call stack (glibc `backtrace`, stored
  as module offsets), the effect technique and pass in use, and its target. The effect runtime
  reports passes through `rendvk_census_pass`, a weak symbol called from `Metal/Effect.cpp` under
  `BF2_REND_VK` (now defined for `bf2_dxvk_effect` in the Vulkan build). `tools/rendvk/census.py`
  resolves stacks with `addr2line` and groups paths by owner, the first frame outside the state
  manager's wrappers and the native vtable thunks. The README has the commands.
- Walk: `tools/rendvk/menu-walk.txt`, `--skip-intros`, 1280x800. Login, main page, the BFHQ and
  Join Internet "not online" dialogs, Join Local and Create Local, single player and three map
  selections, community (both tabs), every options tab, credits, then Dalian Plant single player
  through loading to the loaded-map screen. The same script on the D3D9 flavour captured every
  page as expected. Script frames run ahead of presents while the map loads (10587 frames
  against 9220 presents in one run), so the census logs its present count and the tool places
  the phases by log order.

Per frame, everywhere in the menu (20342 presents; target is the back buffer throughout):

| Owner | Call | Technique | Per frame | Task |
| --- | --- | --- | ---: | --- |
| `FontRenderer::flush` (`GeomMisc/FontSystem/SwiffFont.cpp`) | `DrawPrimitive` | `RegularScaled` (Font) | 32.6 | M1.6 |
| `sr_drawLineStrip` (`Geom/SwiffRender.cpp:1919`) | `DrawPrimitiveUP` | `Line` | 26.4 | M1.5 |
| `flushStrip` (`Geom/SwiffRender.cpp`) | `DrawPrimitive` | `Shape` | 24.6 | M1.5 |
| `flushStrip` | `DrawPrimitive` | `ShapeTextureWrap` | 3.1 | M1.5 |
| `rendererBeginScene` (`RendDX9/RendDX9Draw.cpp`) | `Clear` | - | 1 | M1.2 |
| `SwiffRender` begin display | `Clear` | - | 1 | M1.5 |

On some pages:

| Owner | Call | Technique | Per frame | Pages | Task |
| --- | --- | --- | ---: | --- | --- |
| `flushStrip` | `DrawPrimitive`, depth/stencil bound | `Shape` | 11.1 | login, MP, SP, community, options, credits, loading | M1.5 (masks) |
| `FontRenderer::flush` | `DrawPrimitive`, depth/stencil bound | `RegularScaled` | 13.0 | same, inside masks | M1.6 |
| `flushStrip` | `DrawPrimitive` | `ShapeTextureClamp` | 1.0 | MP, SP (map previews), community, options, loading | M1.5 |
| `flushStrip` | `DrawPrimitive`, depth/stencil bound | `ShapeTextureWrap` | 6.0 | credits | M1.5 |

Once, at startup (all stay skipped; none shows in the menu):

- `rendererRenderProbe` (`RendDX9Init.cpp`), from `rendererProbeMultisample`: `Clear`, one
  `DrawPrimitiveUP`, `StretchRect` from the back buffer and `GetRenderTargetData`. It reads the
  pixels back to see whether edges were blended; the stand-in returns zeros, so a requested
  multisample mode would be disabled. Matters with anti-aliasing (M4).
- `createShadowResourcesBody` (`Geom/XpLightManager.cpp`): sets and clears the 1024x1024 shadow
  map (format 111, with a D24S8 depth surface) and restores the back buffer, at creation and
  again from `handleLostDevice` after the startup `Reset`. Shadows are M4.
- `TextureManager::reupload` on that reset: two `UpdateSurface` copies (256x128 A8R8G8B8 and
  128x128 DXT1), covered by M1.3.

Not seen, and the plan changed for them: `QuadDrawer`, `QuadOutputCache`, `MemeTexture`,
`FSQuadDrawer`, `OverlayTexture` and `LoadingScreen.cpp` drew nothing (M1.7 and M1.9 dropped);
`FontSystem.cpp` made no glyph-cache copies (M1.6 revised); `TS0`-`TS3` and the font's `Regular`
and `SelectionQuad` were not reached (no text was selected or typed). The menu background movie is
a Swiff fill fed by `Video.cpp` (M1.8 note). The census does not see texture locks, so the texture
formats the menu uses are listed by M1.3 itself.

Not covered: the intro videos (the walk skips them), typing into edit fields, the server browser
with servers in it, and the in-game menu.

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
