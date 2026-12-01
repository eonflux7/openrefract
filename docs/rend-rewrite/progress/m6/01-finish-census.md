# M6.1 Finish census

Status: see the [index](../m6-retail-finish.md).

## Scope

Before designing M6, find out everything retail still draws that the Vulkan build skips or sends to
the D3D9 stand-in, and what the content and the engine give each M6 system. Read the code, run a
full session with the draw census (`BF2_REND_VK_CENSUS`) and temporary counters (not committed),
and add a content census script over all levels where the content answers the question.

- **The work list.** Every path that still skips or reaches the stand-in in a session: the menu, a
  map load, the spawn screen, play with the HUD on (minimap, map, scoreboard, nametags, kill
  messages, chat, the commander's and squad screens), a vehicle (cockpit, gunner views, a
  TV-guided missile), a weapon's scope, death and respawn, underwater, and a firefight. For each: its
  caller, its calls per frame, the phases it appears in and what it draws in retail. The Ra queues
  still filled and emptied unread, by queue and filler; the stand-in's textures and render targets
  by creator; its queries.
- **Sun shadows.** Retail's shadow maps: views, sizes and distances per video quality, which objects
  cast (template and object flags), the overgrowth's shadow geometry. The sun's direction per level.
  Which content carries baked sun visibility (the lightmaps' green channel on the terrain and the
  statics, the bundled meshes' sun factor) for the far shadow mask.
- **Point lights.** The light-source templates in the content (type, radius, colour, attenuation,
  shadow flag) and what carries them (muzzle flashes, explosions, vehicles); live counts in a
  firefight; retail's per-object gather and its limits.
- **Fog and the draw range.** Per level: `Sky.con`'s fog (start, end, colour), view distance and
  far plane; the underwater and water fog; what reads the fog on the CPU (the nametags).
- **The flare and the glows.** The sun flare (template, occlusion), the bundled additive glows
  (templates, materials, counts per level), and post-production's glow.
- **Post-production.** The modes reachable in vanilla 1.50 (TV, shell shock, glow, fake HDR, tear
  gas, night vision, watermark), what turns each on, and what each draws.
- **Anti-aliasing and the video options.** Each video option and what it changes in the Vulkan
  build today; the anti-aliasing settings retail offers.
- **The session.** What a disconnect and reconnect and a server map change do in the Vulkan build
  now, and which stability run can be set up here (configuration, length).
- **The removal.** The renderer image's units outside `Code/RendVk/` that still use the D3D9 layer,
  D3DX or the texture bridge, grouped by what replaces or removes them.
- **Budgets.** M5.14's frame times against the target hardware, as M6's frame budget.

## Done when

The notes answer each point with evidence, give each later task its inputs and numbers, and propose
the M6 task list and the design questions to settle with the owner.

## Notes

### 2026-12-01 — done

Evidence: the code named below; `tools/rendvk/finish_census.py` (new) over all 22 levels and the
shared archives; `tools/rendvk/session.txt` (new), run once through `tools/rendvk/run.py` with
`BF2_REND_VK_CENSUS` (run `20261201-150548-m61-census`: Dalian Plant single player, 16 players with
bots, RelWithDebInfo, 1280x800, 18,855 presents, validation 0/0, exit 0) and temporary counters in
the light manager's frame, `renderQueuesDiscard` and the world half (not committed): the live lights
every 600 frames, the Ra queues' entries every 600 frames, post-production's state on each change.
The session went through the loaded-map screen, the spawn screen, a spawn, the HUD while turning and
walking, the map key three times, the scoreboard, the squad screen, the commo rose, the rifle's zoom,
a burst of fire, the camera under and over the sea and two minutes of fighting under the scripted
camera with the HUD on. Not reached by the script: a vehicle (cockpit, gunner view, a TV-guided
missile), the commander's camera, death and the respawn, a networked server. Their paths are taken
from the code below.

**The work list.** In the whole session only five paths still reach the stand-in to draw, all
skipped (`census.py --group --methods Draw`):

| Caller | Draws | Calls a frame | Phases |
| ------ | ----- | ------------- | ------ |
| `QuadDrawer::flush` (`GeomMisc/MenuRend/QuadDrawer.cpp`), `QuadWithTexture` pass 1 | the in-game HUD's quads | 19 | every phase from the loaded-map screen on |
| `QuadDrawer::flush`, pass 2 | the same, second pass | 4 | most |
| `NameTagRenderer::drawNames` (`Geom/NameTagRendererDraw.inl`) | name tags | 3 (indexed) | every phase in game |
| `NameTagRenderer::drawIcons` | tag icons | 8.3 | in game |
| `NameTagRenderer::drawArmorBarsAndVehicleIcons` | armour bars, vehicle icons | 1 | squad screen, commo rose, fight |

So the in-game HUD is two units: every HUD element (minimap, big map, scoreboard, squad screen,
commo rose, spawn screen, crosshair, kill messages, text) goes through `QuadDrawer`, and the name tags
through `NameTagRenderer`; none of them draws today (the captures show no HUD at all, which is why
`play-spawned.txt` cannot be played by hand). The HUD's text is drawn into textures on the CPU first
(`FontPorted::drawToTexture` and `NameTagRenderer::bufferItem` reach the stand-in's `UpdateSurface`,
11 and 1 a frame). Swiff (menus, loading screen), the font renderer and the movies already draw
through `Draw2D`.

The world half's skips all logged once (`scene::skip`): `LightManager::renderShadowMaps`, the static,
bundled and skinned meshes' per-object light gather, the queues `RSMTFogPass`, `RSMTFogTransparentPass`
and additive, the sun flare (SkyDome passes 1 and 2), weather. `postProductionPass` was not reached.
No Ra queue received an entry in any frame: every queue filler is ported or out of the build, so the
three queue skips draw nothing and only the calls are left to remove. Retail's `RSMTGlow` queue and
post-production's glow are filled only by `GeometryTemplate.glowing` statics on the expansion's shader
path (`Geom/StaticMesh.cpp`); no vanilla template sets it.

Other stand-in traffic in the session (`census.py --group`): the light manager's start-up resources,
created and never used (six R16F shadow render targets, 12.6 MB; the normal cube,
the specular LUTs, the small light textures, its debug meshes); the renderer's 26 render-path targets
(23.6 MB); the buffer manager's dynamic vertex buffers that Swiff, the fonts and `QuadDrawer` write
(about 22 locks a frame; the 2D halves read them back); the font, Swiff, name-tag and video textures
through the bridge (610 images, 355 MB uploaded in the run); one event query a frame
(`BF2Render.cpp`'s frame-latency queries, answered at once); the frame capture's back-buffer reads
(the test harness); the start-up probe.

Reachable in a session but not reached by the script:

- **Post-production** (`PostProductionFrameWork.cpp`) is active (`postProductionFrameWorkIsActive`)
  on the TV preset (a vehicle HUD component with post-processing: TV-guided missiles, the commander's
  camera, `HudVehicleInformation::updatePostProcessing`), a started tinnitus (shell shock, the
  game logic's event 13), and, on the expansion only, night vision, a flashbang and the gas mask; and
  on the glow byte, which nothing sets in vanilla. Then `postProductionPrepare` and
  `postProductionFinish` still run in the Vulkan build and draw through `FSQuadDrawer` into the
  stand-in (skipped). In the session it stayed inactive (`lightblur 0.45`, everything else off).
- **Vehicles**: cockpits and gunner views are first-person bundled meshes (drawn since M3.11); their
  HUD is `QuadDrawer`'s. Not run.

**Sun shadows.** Retail (`Geom/XpLightManager.cpp`, `lm_renderShadowMaps`): one trapezoidal shadow map
(TSM, 1024², focus 0.52) over the camera's frustum cut at `shadowDistance` 40 m, for the objects whose
template sets `castsDynamicShadow 1` (56 vehicle templates, 38 firearms, the soldier, 5 destroyables,
a few others), and at shadow quality 3 also static casters and the overgrowth's shadow geometry
(`collectHighQualityShadowCasters`, `collectShadowGeometry`); point and spot shadows into a
2048 x 1024 atlas of 28 tiles, which no vanilla light asks for (no light template sets
`castsDynamicShadow`). Shadow quality 0 turns them off (`VideoOptions.cpp`, index 4). The
statics' sun shadow is baked.

The sun's direction per level is `Lightmanager.sunDirection` (table below); its elevation runs from
13° (Kubra Dam) to 60° (Daqing, Blue Pearl). The terrain's lightmaps (64 patches of 512² DXT1; 16 on
Karkand and Blue Pearl) carry the sun in green, and **green is the visibility times the cosine**,
not the visibility alone: lit flat ground holds about sin(elevation), per level (Dalian Plant 0.3 to
0.4 against sin 21.6° = 0.37, Kubra Dam 0.2 to 0.3 against 0.23, Wake Island 0.6 to 0.7 against 0.64,
96 % of its texels in that band). The Vulkan terrain uses green as the shadow input and applies the
cosine again in the lighting (`terrainsurface.slang`, `lighting.slang`), so its sun is too dark by
that cosine: about a third of what it should be on Dalian Plant. The far shadow mask must divide the
cosine out (green over the baked normal's cosine, where that is not small), and the terrain's import
needs the same fix. The statics' atlases (6 to 51 per level, `Lightmaps/Objects`) still need the
same check: retail's static path combines the lightmap with the normal map in a later pass.

**Point lights.** The content's light-source templates (`finish_census.py`):

| What | Type | Templates | Range (attenuation 1 / 2, m) | Shadows |
| ---- | ---- | --------- | ---------------------------- | ------- |
| muzzle flashes | point, dynamic | 27 | 0 to 1.5 / 0.75 to 8 (tank 10 / 20) | none |
| explosions and vehicle explosions | point, dynamic | 25 | 0 to 8 / 1 to 15 | none |
| other effects (missile ignition, backblast, burning wreck) | point, dynamic | 3 | to 6 | none |
| placed: `houselight_big_lightsource` (carried by the glow bundles), `baselight_lightsource`, `streetlight` (point), `lightobject2_lightsource` (spot) | point / spot | 4 | 2 to 10 | static flag only (`castsStaticShadow 1`) |
| `LightmapAmbient1`, `2` | directional, bake only | 2 | | |

Colours reach 2.9 (the HDR explosions). Vanilla levels do place lights, inside the glow bundles:
`glow3` carries `houselight_big`, which carries a 4 to 5 m white point light (`glowshit`, `glow2`,
`glow2_xp2`, `glow3_xp2` likewise); 11 levels place none, Clean Sweep 107 (with 18 `baselight`s),
Midnight Sun 82, Sharqi 60, Dalian Plant 33 (table below). This corrects PLAN.md's M7 note that
vanilla levels place no lights. Their baked share is in the lightmaps' red channel.

Live in the session: 33 to 36 lights registered with the light manager (Dalian's 33 placed ones and
up to three effect lights at once in the fight), none active in any frame: a light is active only
within 100 m of the camera and in its frustum (`updateXpLight`), and the per-object gather that would
use it is skipped. Retail caps the lights per mesh by the lighting quality (0 to 3) and culls effect
lights beyond 0, 50, 100 or 200 m (`VideoOptions.cpp`, index 3).

**Fog and the draw range** (`finish_census.py`; retail's fog is `RaCommon.fx`'s `calcFog`:
f = max((end − base·d) / (end − start), w) − ((d − start) / (end − start))³, the share of the surface
kept at view depth d, so the fog grows linearly by `base` up to 1 − w and cubically towards `end`):

| Level | Sun direction | Fog start / end / base / w | View (m) | Fog 50 % at | 90 % at | Fog at 100 m | Water fog | Flare |
| ----- | ------------- | -------------------------- | -------- | ----------- | ------- | ------------ | --------- | ----- |
| Dalian Plant | 0.53/-0.37/-0.77 | 0/610/0/0.5 | 610 | 484 | 589 | 0.00 | 10/250/1/0.5 | yes |
| Daqing Oilfields | 0.49/-0.87/-0.08 | 10/450/2/0.85 | 450 | 320 | 410 | 0.16 | 10/250/1/0.5 | no |
| Dragon Valley | -0.68/-0.68/-0.26 | 0/500/0.4/0.4 | 500 | 314 | 414 | 0.09 | 10/250/1/0.5 | yes |
| FuShe Pass | 0.31/-0.75/-0.59 | 15/400/1/1 | 400 | 321 | 387 | 0.01 | 0/30/2/0.5 | yes |
| Great Wall | 0.76/-0.39/0.52 | 10/450/2/0.5 | 475 | 112 | 334 | 0.44 | 10/250/1/0.5 | yes |
| Gulf of Oman | -0.42/-0.79/-0.44 | 0/450/0.25/0.5 | 400 | 310 | 396 | 0.07 | 10/250/1/0.5 | yes |
| Highway Tampa | 0.76/-0.42/0.49 | 10/450/5/0.3 | 450 | 46 | 268 | 0.71 | 10/250/1/0.5 | yes |
| Mashtuur City | 0.52/-0.75/0.41 | 30/200/1.4/0.4 | 200 | 80 | 144 | 0.67 | 10/250/1/0.5 | yes |
| Midnight Sun | 0.72/-0.35/0.60 | 10/425/0.8/0.7 | 450 | 253 | 360 | 0.18 | 1/30/1/0 | yes |
| Operation Harvest | -0.21/-0.63/0.75 | 20/470/1.6/0.6 | 500 | 229 | 378 | 0.32 | 10/80/5/0.1 | yes |
| Operation Road Rage | 0.68/-0.55/-0.48 | 75/400/1/0.5 | 425 | 213 | 314 | 0.08 | 5/80/5/0.1 | yes |
| Operation Smoke Screen | 0.95/-0.32/0.03 | 10/540/0.5/0.7 | 550 | 326 | 458 | 0.08 | 5/75/2/0.5 | yes |
| Operation Blue Pearl | 0.49/-0.87/-0.08 | 0/90/2/0.6 | 90 | 42 | 72 | 1.00 | 10/90/1/0.5 | no |
| Operation Clean Sweep | 0.10/-0.31/0.95 | 0/600/2/0.6 | 600 | 278 | 476 | 0.34 | 0/20/3/0.5 | yes |
| Road to Jalalabad | 0.19/-0.63/-0.75 | 5/260/1/0.5 | 270 | 114 | 193 | 0.42 | 10/50/1/0.5 | yes |
| Sharqi Peninsula | -0.69/-0.35/0.64 | 30/190/0.5/0.75 | 195 | 134 | 169 | 0.21 | 1/15/30/0.5 | yes |
| Songhua Stalemate | 0.47/-0.66/-0.59 | 10/300/7/0.3 | 250 | 22 | 180 | 0.73 | 1/25/1/0.5 | yes |
| Strike at Karkand | -0.26/-0.80/-0.54 | 0/135/2.3/0.4 | 140 | 29 | 90 | 1.00 | 10/250/1/0.5 | yes |
| Taraba Quarry | -0.75/-0.58/-0.32 | 75/535/1/0.8 | 575 | 383 | 484 | 0.05 | 1/1.1/1/0.5 | yes |
| Wake Island 2007 | 0.21/-0.64/0.74 | 0/600/0.25/0.5 | 600 | 414 | 528 | 0.05 | 0/50/0/0 | yes |
| Zatar Wetlands | -0.46/-0.57/-0.68 | 0/440/1/0.7 | 450 | 258 | 372 | 0.24 | 0/20/3/0 | yes |
| Kubra Dam | -0.81/-0.23/-0.54 | 15/600/0/0 | 600 | 488 | 586 | 0.00 | 10/250/1/0.5 | yes |

The view distance is `GameLogic.MaximumLevelViewDistance` (90 to 610 m); the fog's end is within
10 % of it on 20 levels (Gulf of Oman's ends 50 m and Songhua's 50 m beyond it). Two shapes: a cubic wall near the end (Dalian, Kubra, FuShe: under 1 % at 100 m), and a strong
linear haze from the camera (Karkand, Songhua, Highway Tampa, Mashtuur, Blue Pearl: 50 % within 22 to
80 m). Underwater, retail blends to the water fog over 10 m below the surface
(`postProductionUpdateFog`). On the CPU the AI's view distance reads the fog (`BFGame::
getRecomendedViewDistance`) and the name tags read the fog range (`NametagManager::calcFog`); both
stay with the engine.

**The flare and the glows.** The sun flare is `flaresprite`, a static mesh billboard drawn towards
`Skydome.flareDirection` (or the sun) on 20 levels, not under water; its visibility is a D3D9
occlusion query on the billboard (`SkyDome::drawFlare`, mode 1 counts, mode 2 draws), which the
stand-in answers with zero pixels. The glows are 11 bundled meshes in `objects/common/glow` with one
`alpha_one` part each (a texture with `specularlut_pow36`), placed as bundles on 10 levels (3 to 92
per level; `glowshit` and `glow3` on Dalian Plant, 33); retail fades them by a ray to the camera. The
import loads them and does not draw them (2 additive parts on Dalian Plant). Post-production's glow
is not reached in vanilla (above).

**Post-production** draws, when active, through `FSQuadDrawer` from a scene copy: the TV (noise, a
gradient, distortion, interference, colour), the tinnitus blur over the frame history, and on the
expansion the night vision, flashbang and gas mask. In vanilla only the TV and the tinnitus can run.

**Anti-aliasing and the video options.** Retail offers MSAA (`VideoSettings.setAntialiasing`, the
agent profile has 8 samples) through the D3D9 device; the Vulkan scene has no multisampling, and no
anti-aliasing of any kind. The GPU scene keeps each instance's and joint's previous transform
(`meshscene.slang`, M5.2), and the wind its last frame (M5 decision 13); no velocity target exists yet.
The video options (`VideoOptions.cpp`), by index, and what the Vulkan build does with them now:

| Option | Retail | Vulkan build |
| ------ | ------ | ------------ |
| 0 terrain | terrain LOD distance and low quality, undergrowth range 0.5 / 0.75 / 1 and simple shader, roads on or off, sky dome detail | the low-quality terrain at import (`TerrainFile.cpp`), the undergrowth's range scale, the roads' switch |
| 1 view distance / geometry | the renderer's LOD distance floats, the overgrowth's quality scale | the overgrowth's scale through its adapter; the rest not read |
| 2 shader path | effect paths | nothing |
| 3 lighting | lights per mesh, effect-light distance | nothing (no point lights) |
| 4 dynamic shadows | shadows on or off | nothing |
| 5 effects | particle profile, decals on or off | the particles' quality gate on start (M5.10), the decals' flag |
| 6 textures | mips skipped | the texture load's skip |
| 7 filtering | anisotropy | nothing: each native sampler fixes its own (4 to 16) |
| antialiasing, resolution | MSAA, display mode | no MSAA; the window's size |

**The session.** A map unload and reload through the single-player menu works and leaves nothing
behind (M5.14's `reload`). No networked session has run with the Vulkan build. A Linux dedicated
server binary exists (`~/bf2-linux-claude/bin_linux/bf2`, built 2026-11-25 from an older tree); the
game folder's overlay holds a test server configuration on port 16697. The client joins through the
menu's multiplayer page (`SwiffHost::joinServer`); there is no command-line join. A stability run
therefore needs the server rebuilt from this tree and a script that joins it, and covers a join,
play, a disconnect and rejoin, a server map change and a quit.

**The removal.** 82 units of the renderer image outside `Code/RendVk/` still name the D3D9 layer
(D3D9 or D3DX types, Ra queues and shaders, effects, the state manager, post-production), grouped by
what removes them:

| Group | Units | What removes them |
| ----- | ----- | ----------------- |
| The draw layer | `DiceEffect`, `Effect`, `FXParameter`, `ShaderManager`, `Ra/*` (5), `StateManager`, `RenderQueues`, `PostProductionFrameWork`, `BufferManager`, `QueryManager`, `RendDX9Draw`, `RendDX9Init`, `ResourceManager`, `ResourceTracer`, `Texture`, `TextureManager`'s draw parts, `TextureAtlas` (2) | the removal task, after everything below |
| Mesh renderers' D3D9 halves | `StaticMesh*` (6), `BundledMesh*` (6), `SkinnedMesh*` (2), `MeshOptimizer` | their Vulkan halves exist (M3); the D3D9 halves left in shared files go to `#else` arms or out of the build |
| Lighting | `XpLightManager` (shadow maps, LUTs, normal cube, light gather), `HemiMapManager`, `EnvMapManager`, `LightmapGeneration` (2), `StaticMeshLightmapGeneration` | native shadows and lights (M6); the hemi maps' loading moves to the import; the lightmap generation is the editor's |
| 2D and HUD | `SwiffRender`, `FontSystem`, `SwiffFont`, `LoadingScreen`, `FSMoviePlayer`, `Video`, `MovieRenderer`, `QuadDrawer`, `QuadOutputCache`, `OverlayTexture`, `NameTagRenderer`, `NametagManager`, `FSQuadDrawer` | the HUD task (`QuadDrawer`, name tags), then the 2D halves' own parameters and textures |
| Debug and editor drawers | `DebugRenderer`, `Debug*Mesh` (6), `Debug*Graph*` (2), `DebugLineDrawer`, `DebugCircleDrawer`, `EditorSpline`, `SplineControlPoint`, `RoadEditable` | drawn through `Draw2D`'s 3D variant, or logged and refused (none drew in the session) |
| Sky, weather, effects | `SkyDome` (the flare), `LightningManager`, `RainManager`, `ParticleSystemManager`, `MeshParticleMesh*` (2) | the flare task; weather stays logged; the particle templates stay the import's input with their D3D9 parts out |
| Other | `RenderView` (D3DX maths), `VideoOptions` (device caps), `EngineFile`, `Platform/Linux/FrameCapture` (the harness's capture) | own maths, the Vulkan device's caps, the capture through `gfx` |

**Budgets.** M5.14's Release frame on the RTX 2060 at 1280x800: GPU 2.0 to 2.5 ms (median) on the
fly-overs and 3.5 ms in the firefight, the ground's draw the largest part (0.8 to 1.9 ms); the
renderer's CPU frame 0.5 to 0.8 ms. Most of the GPU time scales with pixels, so at 1920x1080 (twice
the pixels) the firefight is about 6 to 7 ms before M6 adds shadows, lights, fog and anti-aliasing.
M6's frame budget is to be set with the owner (below).

**Proposed tasks**, to settle with the owner (numbers not yet fixed):

1. Motion vectors and anti-aliasing.
2. Shadow views: the scene's culling and the heightfield for a list of views (M4 decision 7, M5).
3. Sun shadows: cascades, the far mask from the lightmaps with the cosine divided out, and the
   terrain's double cosine fixed.
4. Point lights: an adapter for the engine's light sources (effect lights, placed glow lights) into
   lights clustered on M5's froxel grid.
5. Fog and the draw range: height fog converted from the table above, the range on a sphere, the far
   plane moved out.
6. The flare and the glows: visibility from the depth buffer on the GPU, the glows' additive surface.
7. HUD and name tags through `Draw2D`.
8. Post-production: the TV and the tinnitus natively; the expansion's modes decided.
9. Video options mapped to the native systems.
10. The session: the dedicated server rebuilt, a networked join, rejoin and map change, the
    stability run.
11. The removal.
12. Close.

**Design questions for the owner:**

- *Anti-aliasing*: temporal (needs the motion vectors; also steadies the dithered fades, the foliage
  and M7's GTAO and reflections), a post filter (SMAA, cheap, no history), or MSAA (the renderer is
  forward, but the cut-out foliage, the dithered fades and every pass would need it).
- *Shadow reach*: how far the cascades go (retail: 40 m, dynamic casters only), whether statics,
  trees and the terrain cast into them, and the cascade count and size per shadow quality.
- *Lights*: whether the placed glow lights light the lightmapped statics and terrain at runtime
  (their light is already baked in red), or only what is not lightmapped (retail's
  `affectLightmappedObjects`); whether any light gets a shadow (none does in vanilla).
- *Fog*: the height falloff and how each level's fog is fitted (matching the 50 % and 90 % depths of
  the table), and whether the sky takes the fog.
- *Post-production*: the expansion's night vision, flashbang and gas mask dropped (unreachable in
  vanilla) or ported.
- *Frame budget*: the target resolution and hardware for M6's numbers.
- *The stability run*: its length and configuration (map, players, bots).
