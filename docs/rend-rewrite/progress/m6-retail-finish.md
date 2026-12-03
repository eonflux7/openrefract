# M6: Retail finish

Goal and done condition: see [PLAN.md](../PLAN.md).

Each task has a file in [m6/](m6/) with its scope, its done condition and its notes. Status lives
only in the table below: `todo`, `active`, `done` or `dropped`. Tasks are listed in the order they
are worked; "After" names the tasks whose results each one builds on, as its scope states, so a
task can move as long as those come first.

## Tasks

| ID    | Task                                                       | Status | After                   |
| ----- | ---------------------------------------------------------- | ------ | ----------------------- |
| M6.1  | [Finish census](m6/01-finish-census.md)                    | done   |                         |
| M6.2  | [Harness at 1080p](m6/02-harness-1080p.md)                 | done   | M6.1                    |
| M6.3  | [HUD and name tags](m6/03-hud.md)                          | done   | M6.2                    |
| M6.4  | [Motion vectors and anti-aliasing](m6/04-anti-aliasing.md) | done   | M6.2                    |
| M6.5  | [Shadow views](m6/05-shadow-views.md)                      | done   | M6.1                    |
| M6.6  | [Sun shadows](m6/06-sun-shadows.md)                        | done   | M6.5                    |
| M6.7  | [Point lights](m6/07-point-lights.md)                      | done   | M6.6                    |
| M6.8  | [Fog and the draw range](m6/08-fog.md)                     | done   | M6.1                    |
| M6.9  | [The flare and the glows](m6/09-flare-glows.md)            | done   | M6.8                    |
| M6.10 | [Post-production and exposure](m6/10-post-production.md)   | done   | M6.4, M6.6 to M6.8      |
| M6.11 | [Frame budget](m6/11-frame-budget.md)                      | done   | M6.3 to M6.10           |
| M6.12 | [Video options](m6/12-video-options.md)                    | done   | M6.4, M6.6, M6.7, M6.11 |
| M6.13 | [The session](m6/13-session.md)                            | dropped | M6.3                   |
| M6.14 | [The renderer owns the device](m6/14-device.md)            | done   | M6.3, M6.10             |
| M6.15 | [2D without D3D9 state](m6/15-2d-state.md)                 | done   | M6.14                   |
| M6.16 | [Code-made textures](m6/16-textures.md)                    | done   | M6.14                   |
| M6.17 | [Load paths off the draw layer](m6/17-load-paths.md)       | done   | M6.14                   |
| M6.18 | [The link without D3D9](m6/18-link.md)                     | done   | M6.15 to M6.17          |
| M6.19 | [Close](m6/19-close.md)                                    | done   | all                     |

## Decisions

Owner decisions of 2026-12-01, after M6.1's census. The full entries, dated, are in the
[README's decisions](../README.md#decisions); tasks cite them by number.

1. **Anti-aliasing**: off, SMAA and temporal anti-aliasing; no MSAA. Amended after M6.4: SMAA T2x
   as a fourth setting, and a sharpening after the two temporal ones.
2. **Sun shadows**: cascades over every caster out to about 150 to 200 m, the lightmaps' baked sun
   (its cosine divided out) beyond; the terrain's double cosine fixed with them. Settled before
   M6.6: forward shadow function, sphere-fitted texel-snapped cascades with depth clamping, a
   penumbra from the light's size (reused by M6.7), the local soldier's body casting, and the
   cascades per quality (off; 3 × 1024² to 150 m; 4 × 1536² to 175 m; 4 × 2048² to 200 m).
3. **Point lights**: every light lights every surface at runtime and may cast a cube shadow (128²
   faces in an atlas, 64² allowed for muzzle flashes), static faces cached, one per-frame budget of
   redrawn faces in priority order (own muzzle flash, explosions, nearest muzzle flashes, lamps);
   the red channel only beyond the lamps' fade distance. Physical model (inverse square, sphere
   lights, the sun's BRDF), intensities calibrated to retail's ratio to the sun; real-world
   intensities with M7's auto exposure. Amended twice before M6.7 (it first kept the lamps baked on
   lightmapped surfaces and the effect lights unshadowed). Settled before M6.7: local views culled
   in one batch with the light's own level of detail; caches of settled casters (automatic, by
   transform changes), movers drawn over a copy; a per-pixel fade against the red channel; the
   ground left out of the faces; per lighting quality low (retail's: red channel, no effect
   lights), medium (64², 100 m, 8 faces a frame), high (128², 200 m, 24), ultra (128², draw range, 48).
4. **Fog**: per-level exponential height fog fitted to retail's 50 % and 90 % depths; the sky fogged
   towards the horizon. Settled before M6.8: a density and a start distance per level (exact on 19
   levels; Songhua Stalemate and Highway Tampa match the 90 % depth), one 300 m scale height above
   the median ground, full fog over the range's last 15 %, the far plane at twice the range, the
   sky fogged by direction, a small sun lobe, the water fog under water. Amended in M6.8: the sky
   takes the fog in a 10 degree band above the horizon only.
5. **Post-production**: the TV view and the shell-shock blur ported; the expansion's modes dropped.
6. **Frame budget**: the harness at 1920x1080, 100 fps (a 10 ms Release frame at p95) on the RTX 2060, on
   Dalian Plant, FuShe Pass, Strike at Karkand and Dragon Valley (the heavy map; Kubra Dam cannot be
   hosted as single player, M6.2).
7. **The flare and the glows** (settled before M6.9, 2026-12-02): one native glare-sprite system for
   both, visibility from 32 depth samples per sprite in a compute pass, smoothed over about 0.1 s,
   one additive draw; the retail layer converts the flare (with retail's view-angle fade) and the
   `alpha_one` glow quads; no additive alpha mode in the material system.
8. **Post-production and exposure** (settled before M6.10, 2026-12-02): the retail layer replaces
   retail's post-production object (its singleton, the tinnitus event, the fog state) and drives two
   native screen effects with a new look: a concussion on the light (bloom-chain blur, double image,
   drained colour, vignette; no frame history) and a camera feed on the picture (monochrome, grain,
   scanlines, rolling tear, dropout). A half-resolution bloom chain now, shared with the concussion.
   AgX with a tuned look and one global EV100, aimed at a good look on every level, not retail parity.
9. **D3D9 out** (settled before M6.14, 2026-12-03): the removal split into four tasks (the device,
   the 2D state, the code-made textures, the load paths) and the link; the device side of
   `RendDX9Init` and `BF2Render` replaced by a retail-layer adapter with shared `.inc` bodies, not
   `#if` arms; link-clean, with the Vulkan build on our own `D3D9Subset.h` and no DXVK, the shared
   headers keeping their D3D types; no warm effect cache for rend-vk; the debug drawers log and
   refuse; each task checked on the scripts its paths reach, every script only at the link.
10. **2D state** (settled before M6.15, 2026-12-03): a current clip in `Draw2D` (target, viewport,
   scissor, stencil clip) set by the retail layer, the rest per draw; the shipped state-setting bodies
   moved into the Vulkan draw halves; CPU vertex rings copied into the frame's memory; the loading
   screen and `OverlayTexture` ported if reached, `FSQuadDrawer` refused.
11. **Code-made textures** (settled before M6.16, 2026-12-03): the light manager's start-up textures
   leave in M6.16, not M6.17, since they share the texture manager's creation with the name tags;
   render-target and depth textures through it log and refuse; Swiff's image files decoded natively
   (libpng, libjpeg, our TGA, BMP and DDS readers).
12. **Load paths** (settled before M6.17, 2026-12-03): cut at the draw layer's entry points, the
   retail layer answering the shader, effect and buffer managers and `Ra::getShader` (name-only
   effects, CPU buffers, no Ra shaders); no `.mfx` permutation lists or quality masks, every bit kept;
   the start-up effects leave in M6.17, so M6.18 is only the link.
13. **The link** (settled in M6.18, 2026-12-03): the compiler proves no D3D9 device call is left:
   the Vulkan build's `D3D9Subset.h` declares `IDirect3D9` and `IDirect3DDevice9` without methods
   and `D3DX9Subset.h` no D3DX function; the other interfaces keep theirs, since no object of theirs
   can exist without the device.

## Summary

M6 is done. Everything retail draws in a session draws through native systems, and the Vulkan build
has no Direct3D 9 left: no device, no stand-in, no D3DX, no effect compiler, no DXVK. Sun shadows
are cascades out to 150 to 200 m with the lightmaps' baked sun beyond; every point light lights
every surface at runtime from the froxel grid and may cast a cube shadow within a per-frame budget,
the lamps' baked share used only past their fade; fog is a per-level exponential height fog fitted
to retail's depths, the range ending on a sphere; the flare and the glows are one glare-sprite
system with GPU visibility; post-production is a bloom chain, AgX with one exposure, and the
concussion and the camera feed as screen effects of a new look. Anti-aliasing is SMAA, SMAA T2x or
temporal, with sharpening. The HUD, the name tags, the menu, the fonts and the movies draw through
`Draw2D` with their own state, every texture is the renderer's own, a map load creates no D3D9
resource and compiles no effect, and the video options drive the native qualities. The four maps fly
over, walk and fight validation-clean with synchronization validation, inside 10 ms at p95 at
1920x1080 on an RTX 2060, and a reload leaves no level resource behind (M6.19).

What was learned and what it changes:

- **The budget came from registers and order, not from cutting features.** Frame constants from
  uniform buffers halved the lit shaders' registers, and the ground drawn after the opaque meshes
  stopped shading what they cover; together they took the fly-overs from 12 to 14 ms at p95 to 6.5 to
  8.5 ms (M6.11) with every feature on.
- **The compiler is the census.** Run counters list only what a run reaches; declaring the device
  interfaces without methods made every remaining D3D9 call a compile error, and the removal's last
  step was driven by that list (M6.18, decision 13).
- **Sync validation still finds what plain validation does not.** The close's only error was two
  uploads of one glare record in a batch with no order between them; buffer uploads now land in call
  order (M6.19).
- **Taste over parity.** The look was tuned for a good result on every level rather than retail's
  numbers (AgX, the sky's fog band, the dry ground's sheen, the foliage's flutter), as the prototype
  allows; M7's new look starts from there.
- **Still missing**, all planned or dropped: weather (not planned); the session and the rejoin
  scripted (M6.13, dropped: the owner's networked play covers them); the debug drawers, which log
  and refuse; the editor's and the tools' D3D9 capture paths (top-down screens, hemi maps, env maps,
  movie recording), which log and refuse in the Vulkan build. Two geometry-pool ranges are left at
  device destruction in every run (M6.19), not yet traced.

## Notes

Milestone-wide notes. Each task's notes are in its own file.

### 2026-12-01 — M6 plan

Starting points, from M5 and a first read (nothing run yet; M6.1 checks it):

- The world half logs and skips, once each: `LightManager::renderShadowMaps`, the queues
  `RSMTFogPass` and `RSMTFogTransparentPass`, the additive queue (the bundled glows), the sun flare
  (SkyDome passes 1 and 2), `postProductionPass`, and weather (not planned); the static, bundled and
  skinned meshes' per-object point-light gather and dynamic shadows are logged and skipped where the
  scene takes their state (`Mesh/*Scene.cpp`), and the overgrowth's `collectShadowGeometry`
  (`Adapter/Overgrowth.cpp`).
- M5.14's firefight (HUD off) still sent the stand-in about 13 `DrawPrimitive` and 3
  `DrawIndexedPrimitive` calls a frame that draw nothing, and one event query a frame; their callers
  are not named yet.
- The Vulkan build draws no in-game HUD (`play-spawned.txt`); the menu, loading screen and the
  spawn screen's clicks work.
- 82 translation units of the renderer image outside `Code/RendVk/` still name the D3D9 layer
  (D3D9 or D3DX types, Ra queues and shaders, effects, the state manager, post-production).

### 2026-12-02 — the foliage's flutter slowed to 1 Hz

The owner saw the trees' foliage shake unnaturally fast, and temporal anti-aliasing jitter on it in a
held view. Both came from the wind's flutter: at 3 Hz it moved each leaf card (a clump 1 to 2 m
across) by up to 6 cm, about 0.75 m/s, at every height from 3 m up, where the sway reaches 0.06 m/s
at 6 m and 0.4 m/s at 15 m. Measured on the Dalian birch stand held still (with the plant's edges
as control), 10 consecutive frames with the wind advanced 0.01 s each (`BF2_REND_VK_WIND_STEP`,
added for this: captures stall a frame about 150 ms), the share of pixels whose luma varies by more
than 4 of 255, temporal: wind held 0.19 %, sway only 0.24 %, flutter 1 Hz 0.41 %, flutter 3 Hz
0.90 % (edges 0.24 to 0.28 % throughout). With the wind held still the foliage is as stable as the
edges, so the resolve itself is not at fault: the leaves' cut-outs moving about a pixel a frame
lose their history to the clip. The flutter now runs at 1 Hz (`Wind/Wind.h`); its amplitude and
the undergrowth's (2 cm) are unchanged. `BF2_REND_VK_WIND` also takes the sway's and the flutter's
frequencies.

### 2026-12-02 — the wire fences' cut-out and the terrain's sun sheen

The owner saw Dalian Plant's wire fences drawn solid black and the sunlit terrain look plastic. The
fences (`wirefence_*`, `BaseDetailNDetail` with alpha mode 1) keep their cut-out in the detail map's
alpha (`common_alpha_01_de.dds`); retail's alpha test reads the base times the detail alpha
(`RaShaderSTM.fx`, `getCompositeDiffuse`), ours read the base's alone. The standard surface gains
`alphaTimesDetail` (`kStandardAlphaTimesDetail`), which the static import sets on cut-out materials
with a detail map (bundled meshes put a GI map in that slot, so it is not the default); the retail
static layers multiply the detail alpha into their cut-out test. The cut-out prepass and the local
views sample the detail too.

Retail's terrain is lit diffusely (`TerrainShader_Hi.fx`; only the environment-mapped layers
reflect), and most of its detail maps are DXT1, so there is no gloss to carry over as on the
statics. At roughness 0.8 to 0.95 the sun lobe still reaches full Fresnel at a grazing view towards
the sun, and with specular occlusions of 0.35 (grass) and 0.5 (tarmac, rock) it washed the ground out
to a flat grey sheen next to its diffuse albedo of about 0.1. The dry classes' specular occlusion is
now 0.1 (grass, default and far), 0.15 (sand, beach, gravel), 0.2 (tarmac, concrete, cobble, rock,
stone), 0.3 (mud) and 0.5 (snow); the wet layers keep 1. Checked on Dalian Plant with held views
facing the fences and towards, across and away from the sun, before and after: the fence shows its
wire with the container behind it, and the paved ground towards the sun keeps its texture.

### 2026-12-02 — the gunner's machine gun, the sparks, the shore and the puddles

Four of the owner's reports, each traced to its cause:

- **The jeep gunner's M2 half transparent** (the HMMWV's gunner seat on Dalian Plant). The gun's one
  material is `alpha_test` with `colormapgloss`, whose colour alpha holds the gloss, so retail tests
  the colour's brightness, `dot(texDiffuse.rgb, 1)` against 15/255 (`RaShaderBM.fx`,
  `_HASDOT3ALPHATEST_`), on the texel as stored. Ours summed the linear colour from the sRGB view,
  which dark colours sink under the cut-off: on `ushmg_m2hb_c.dds` 94.8 % of the texels were cut,
  against retail's 1.3 %. `kStandardAlphaFromBrightness` now sums the sRGB-encoded colour.
- **Blobby sparks.** The 44 spark emitters draw `mp_spark`, a tube 4 mm across and 19 mm long at
  scale 1 whose texture fades from head to tail; the import drew a soft disc a twentieth of the scale
  wide (15 cm at scale 3, the real spark 1.3 cm). Additive mesh particles now take their width and
  length from the mesh's bounds (`Desc::aspect`), stretch by a hundredth of a second of motion per
  unit of the template's directional scale ([CHOSEN]: retail's own use of it is not recovered), and
  draw untextured as a streak, bright at its head and fading to its tail, at least 1.5 pixels wide
  (`Desc::minPixels`, the opacity divided by the widening).
- **Whitish grass in shallow water.** The shore foam and the shore fade read the depth under the
  surface from the scene's depth, so grass blades within 40 cm of the surface took foam in their own
  shapes and those within 15 cm no water at all. The shore's depth is now the ground's under the
  point (the heightfield, `WaterFrame::ground`); the scene's depth still gives what the light crosses.
- **Puddles on seven levels** (Daqing Oilfields, Great Wall, Kubra Dam, Operation Smoke Screen,
  Songhua Stalemate, Taraba Quarry, Zatar Wetlands: their environment-mapped detail layers). Retail
  mixes the sky's cube in by the layer's colour alpha, a patchy mask up to about a half; ours ignored
  the alpha and made the whole layer semi-gloss (roughness 0.35, no specular occlusion). Terrain
  layers gain puddles (`Layer::puddles`): the colour alpha times it is a share of still water,
  darker, smooth (roughness 0.05) and flat. The import sets twice the alpha on those layers, which
  otherwise keep their dry class by name.

### 2026-12-02 — the frame budget before the video options

The owner swapped M6.11 and M6.12: the frame budget comes first, so the video options wire the
qualities with the numbers it tunes. References to either task were renumbered with it.

### 2026-12-02 — the scene walk culled with the object manager's own constants

The owner saw statics, bundled meshes and soldiers fade in well inside the fog, most of all from a
helicopter. The walk (`Adapter/SceneWalk.cpp`) converts retail's distance cull with the object
manager's constants, and read them in the deferred pass. The renderer swaps its own set, the
geometry quality's (`VideoOptions::apply`: 6/6/40, 7/8/60, 8/10/80), into the object manager only
around the drawer's visibility update and draw, and restores the object manager's 4/5/100 before
the deferred pass, so every object faded at half retail's distance. The adapter's visibility update
now notes the constants for the walk (`sceneWalkNoteCullConstants`), which logs them when they
change. Checked on Dragon Valley at high quality: `cull constants 8, 10 for soldiers and vehicles,
minimum 80 m`.

### 2026-12-02 — statics and bundled meshes culled by pixels on screen

With the constants fixed, retail's cull still hides an object once its cull radius covers about
20 pixels at 1080p (high quality; twice that at low), a cut-off set for 2005's draw-call budgets.
The GPU scene gains a cull by the radius on screen in the camera's pixels (`Cull::byPixels`, with
`gpuscene::setMinPixels`, 2 by default, `BF2_REND_VK_CULL_PIXELS` to tune; the same fade band, the
camera's projection so the resolution, field of view and zoom count, a depth view's size scale on
top). The walk gives it to static and bundled meshes, with the template's cull-radius scale; soldiers,
vehicles, what hangs below them and skinned meshes keep retail's cull, since the engine updates only
what its own walk visits (M7's draw distance takes them on). Video options (M6.12) can drive the
minimum.

Checked on Dragon Valley from 125 to 140 m up looking over the village (scratch views; medians of
the held frames): at 2 pixels 296 to 790 instances visible and at most 6 fading, at 20 pixels 229 to
762 with up to 20 fading, so at 2 pixels the statics reach the 500 m range, where the fog already
hides them. The fly-over's timing run: interval 4.89 / 7.36 ms p50 / p95 (run
`20261202-200407-pixelcull-timing`), within decision 6's 10 ms.

### 2026-12-03 — the session dropped

The owner dropped M6.13: the owner has played networked sessions with bots extensively on the
Vulkan build, which covers the join, the play and the map change it planned to script. The
close (now M6.19) keeps a single-player map reload leaving nothing behind (the renderer's teardown), not the
session or the rejoin.

### 2026-12-03 — the removal planned

The old M6.14 (D3D9 out) is split into M6.14 to M6.18, and the close moves to M6.19 (decision 9).
Where it starts: a Dragon Valley fly-over (run `20261202-200407-pixelcull-timing`) reaches 13 stand-in
methods, all but one draw-free: `BeginScene`, `EndScene`, `Present` and `Clear` drive the Vulkan frame
(about 8,900 frames), one query is issued and read back every other frame, the fonts' textures are
copied by `UpdateSurface` (162), and one `Reset`, blit and readback. The build still has about 100
renderer units that use D3D9 interfaces, D3DX or `RendDX9Base.h` (114 units include it), and native
code reaches the device through `bridge::device()` 164 times. Every map load still compiles the
retail effects (`compileEffectFromFile`), and `bf2_client` links the effect compiler, vkd3d-shader,
MojoShader and the D3DX libraries.
