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
