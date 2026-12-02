# M6.3 HUD and name tags

Status: see the [index](../m6-retail-finish.md). After M6.2.

## Scope

The in-game HUD and the name tags draw (M6.1: the only paths still drawing through the stand-in).

- `QuadDrawer::flush` records its quads through `Draw2D`, as the menu's 2D halves do, with its two
  `QuadWithTexture` passes' states and parameters; the HUD's textures (loaded maps, the fonts drawn
  to textures, the minimap) found through the bridge or `texture::of`.
- `NameTagRenderer`'s names, icons, armour bars and vehicle icons the same way, with the fog the name
  tags read.
- `session.txt`'s captures show the spawn screen, the HUD, the map, the scoreboard, the squad screen
  and the commo rose; `play-spawned.txt` can be played by hand.

## Done when

Every HUD screen the session reaches draws, the stand-in's draw census shows no skipped draw in a
session, and the run is validation-clean.

## Notes

### 2026-12-01 — done

**The 2D helper** (`Draw2D`) takes two more things: the vertices' z through the transform
(`kDepth`, for draws whose depth is tested or clipped), and a second texture at a second pair of
coordinates (`LayeredVertex`, `Layer2`): its alpha masks the first's, it is mixed into the first by a
value, or it replaces the first where that value is below u. The internal vertex is 32 bytes; the
24-byte callers are widened on copy.

**`QuadDrawer::flush`** (`Hud/QuadDrawerDraw.inc`) keeps the shipped body and records its batch through
`Draw2D` in place of `DrawPrimitive`. `PortedMenuShader.fx`'s `QuadWithTexture` is three passes: the
vertex colour, times texture 0, and that with texture 1's alpha as a mask. The draw takes the pass,
both textures (`texture::of` of the Meme textures' engine textures, so file loads and code-made
textures alike) and matWORLD × matPROJ from the drawer's own state, not from the effect. The pass's
render states (blending, the alpha test, the depth test) still reach it through the stand-in's draw
state.

**The name tags** (`Hud/NameTagDraw.inc`): the seven draw functions keep their shipped bodies and
draw through `ntDrawQuad` and `ntDrawIndexed`, which call the renderer's draws in the D3D9 build
(objects compared: instructions unchanged, as for `QuadDrawer.cpp`, `FXParameter.cpp` and
`Texture.cpp`). In the Vulkan build each draw reads the technique and its parameters back from the
effect, reads the vertices (and the names' indices) through read-only locks, runs the technique's
vertex shader from `Nametag.fx` on the CPU (names, arrows, the health, ammo and armour bars, the
icons) and records its pixel shader as a `Draw2D` mode: the bars' empty texture past `HealthValue`,
the icons' flash icon mixed by `CrossFadeValue`. The icons and bars are file loads, which have no
D3D9 texture the effect could hand back, so `FXParameterImpl::setValue` tells the renderer which
texture each texture parameter was given (`texture::effectTexture`; forgotten in `textureDtor`). The
fog the name tags read stays the engine's, in the alphas the manager computes.

**Run** `20261201-163232-m63-hud` (`session`, RelWithDebInfo, 1920x1080, `BF2_REND_VK_CENSUS`): pass,
18,553 presents, validation 0/0. Every capture shows its HUD: the spawn screen, the minimap (masked
round), the big map, the scoreboard, the squad screen, the commo rose, the scope, kill and chat
messages, name tags with their distances and the control-point icons. The census's only draw to the
stand-in is the start-up probe (`rendererRenderProbe`, M6.14, the device task); the HUD's and name tags' 32 skipped
draws a frame are gone. The session's captures are its new baseline. The other scripts' baselines
predate the HUD and will differ where it shows; they are refreshed as those scripts next run.

Not reached by the script: the health, ammo and armour bars (they need a medic, support or engineer
viewer and a hurt teammate) and the off-screen arrows; their draws are written from `Nametag.fx`
but not yet seen. `play-spawned` by hand is the owner's check.
