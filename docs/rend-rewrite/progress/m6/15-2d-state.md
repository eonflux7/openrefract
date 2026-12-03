# M6.15 2D without D3D9 state

Status: see the [index](../m6-retail-finish.md). After M6.14.

Today `Draw2D` takes the blend, stencil, cull, alpha-test, viewport and scissor from the D3D9 state
the 2D halves set (`bridge::pass`), the 2D halves read their shader parameters back from the retail
effects, and they write their vertices into the buffer manager's dynamic buffers (about 22 locks a
frame), which they then read back.

## Scope

The 2D halves describe their draws to the graphics layer themselves.

- `Draw2D` takes its state explicitly: a blend mode, the stencil test and write, the scissor, the
  viewport and the target (the back buffer, or a render target of the renderer's). `bridge::pass`
  and `bridge::DrawState` go.
- Swiff, the fonts, the movies, the loading screen, `QuadDrawer`, the name tags, `OverlayTexture`
  and `FSQuadDrawer` set their own state and shader parameters (their Vulkan draw halves in
  `Swiff/`, `Font/`, `Movie/`, `Hud/`), and no longer call a D3D9 state setter or read an effect.
- Their vertices go to the frame's transient memory, not to the buffer manager.

## Done when

No 2D half calls a D3D9 state setter, reads an effect parameter or locks a buffer-manager buffer;
the menu, the loading screen, the spawn screen, the HUD (map, scoreboard, squad screen, commo rose,
name tags) and a movie draw as before, checked against the current captures.

## Notes

- 2026-12-03: planned (decision 9).
- 2026-12-03: settled (decision 10): a current clip in `Draw2D` set by the retail layer, the rest per
  draw; the shipped state-setting bodies moved into the Vulkan halves; CPU buffers copied into the
  frame's memory; the loading screen and `OverlayTexture` ported if a script reaches them,
  `FSQuadDrawer` refused.

### 2026-12-03 — census and baseline

The stand-in's census now records the state setters too (`SetRenderState`, `SetTexture`,
`SetViewport` and the rest; `Census.h`). Over `twod`, `menu-walk`, `session`, `spawn` and `reload` at the
start (run `20261203-021631-m615-census-head`), the 2D callers still on D3D9 were Swiff's draw half
and its display (viewport, margin clear, scissor), `fontvk::drawPass`, `fsmvk::drawPass`,
`quadvk::draw`, the name tags, and the buffer-manager locks of the font, Swiff, `QuadDrawer`, the
name tags and the movie. Every 2D target was the back buffer, and only Swiff set a viewport. No
script reaches `LoadingScreen::draw`, `OverlayTexture::draw` (the console does not open in the
menu), `FSQuadDrawer` or `QuadOutputCache::draw`.

The baseline was taken with a `[TEMP]` logger in `Draw2D` (`BF2_REND_VK_2D_STATES=1`, removed again)
that printed each distinct state a half drew with: 13 states over the five scripts (runs
`20261203-022629-m615-before` and `-023356-m615-before-twod`). New script `twod`: the intro movies,
which no other script plays, and the login page after them.

### 2026-12-03 — what was built

- `Draw2D` takes its state explicitly. Each draw carries its blend, cull (D3D9's winding), alpha test
  and depth test; the clip stays set between draws: the viewport, the scissor, Swiff's stencil masks
  (`Stencil::writeMask` and `insideMask` with a reference) and the colour writes, with
  `masking`/`setMasking` for Swiff's push and pop. The helper keeps its pass open across draws
  (`screen::holdPass`; the stand-in's passes take their turn the same way, and `screen::clear`,
  `present` and `readBack` end whichever is held). `draw2d::CpuBuffer` is a draw half's buffer in
  CPU memory. `bridge::pass`, `bridge::DrawState`, `bridge::endPass` and `backBufferFormats` are gone;
  their callers end the held pass through `screen::endPass`.
- Swiff: `ringAdvance`, `applyStyleState` and the mask trio moved from `SwiffRender.cpp` into
  `Geom/SwiffRenderDraw.inc` unchanged; the display's device and state-manager statements became
  seams there (`displayBegin`, `displayClear`, `displaySetViewport`, `displayTransform`,
  `displayStates`, `displayScissor`, `displayPop`, `displayEnd`, `ringCreate`, `ringRelease`), called
  in their shipped places. The Vulkan half records the style into its own state and sets the clip.
- Fonts (`FontRendererDraw.inc`): the renderer's buffer calls are seams; the Vulkan half's lock
  returns CPU memory, so the run logic that reuses earlier frames' vertices works unchanged, and
  `flush`/`drawSelection` draw with Font.fx's state (alpha blending; depth and cull off, as every
  caller leaves them).
- Movie (`FSMoviePlayerDraw.inc`): the quad's buffer calls are seams; the Vulkan `drawFrame` draws
  the Screen technique's state with D3D9's default depth (test and write, less or equal), as the
  baseline showed.
- `QuadDrawer`: `beginFrame`, `endFrame`, `uploadStateParams`, `flush` and the vertex buffer moved
  into `GeomMisc/MenuRend/QuadDrawerDraw.inc`. The Vulkan `uploadStateParams` writes the same values
  into its own record (`quadvk::State`), which keeps them between flushes as the effect's
  parameters did (the alpha test and the depth mode are only ever switched on), from
  PortedMenuShader.fx's defaults; culling is D3D9's default (counter-clockwise), as the baseline
  showed; no vertex buffer.
- Name tags: inline seams in `NameTagRendererDraw.inl` (`ntTechnique`, `ntSetValue`, `ntSetInt`,
  `ntSetParam`, `ntBegin`, `ntStatePush`, `ntBindStream`, ...) and `NameTagRenderer.cpp` (the buffer
  calls), whose D3D9 versions are the shipped calls. Inline rather than moved, because the 700 lines
  of draw functions would otherwise be duplicated. The Vulkan half (`NameTagDraw.inc`) keeps a
  record of Nametag.fx's parameters (an array set from its first element keeps the rest, as
  `SetArrayRange` does) and the buffers in CPU memory (`NameTagBuffers.inc`, counting the
  renderer's references; the buffer manager's own has no counterpart).
- `LoadingScreen::draw`, `OverlayTexture::draw` and `FSQuadDrawer`'s eight draw entry points log
  their name (at most 16 lines per unit) and draw nothing in the Vulkan build. `OverlayTexture`'s
  quad buffer is CPU memory, since its rebuild still runs at construction and after a reset.

### 2026-12-03 — checks

- The 13 distinct states are the same before and after (run `20261203-024032-m615-after`, the stencil
  reference and a disabled scissor's rectangle aside).
- Captures, after against before: the movies, every menu page and the spawn screen are identical or
  within 0.2; the in-game captures differ by the run-to-run variation of the scene (spawn facing,
  bots, chat), with the HUD, map, scoreboard, squad screen, commo rose and name tags as before. The
  first `leader` capture caught the squad screen's map still opening; two reruns showed it complete.
- Census after (run `20261203-030255-m615-final`, the finished build): no 2D half sets D3D9 state,
  reads an effect or locks a buffer-manager buffer. The 2D halves still reach D3D9 through textures:
  the font and name-tag atlases' `CreateTexture`, `UpdateSurface` and locks, Swiff's image uploads
  (M6.16). Two buffers are still created and never used: `FSQuadDrawer`'s (its draws are refused)
  and `FontPorted`'s; they go with the buffer manager (M6.17, M6.18). Other callers left: the renderer's
  start-up, reset and event paths (`initializeD3DSubsystems`, `rendererNullSetResources`,
  `handleECCoreEvent`), `postProductionUpdateFog`, `XpLightManager`'s shadow resources, and the
  mesh templates' loading locks (M6.17).
- `twod`, `menu-walk`, `session`, `spawn` and `reload` pass, validation clean, no refusal reached;
  the D3D9 client (`linux-client`) builds.
