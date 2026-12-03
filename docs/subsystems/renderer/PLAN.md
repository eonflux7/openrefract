# Plan

Milestones in order. Each one is expanded into tasks in `progress/` when it starts; until then
its entry here is rough and may change. Task status lives only in the milestone files.

Status: `planned`, `active` or `done`.

## M0: Foundations (done)

Goal: the boundary is verified, the new renderer flavour builds beside `RendDX9`, and Vulkan
draws inside the real client.

Done when: the client starts with the new renderer, clears the screen and draws one pipeline from
the shader pack, validation-clean; `RendDX9` still builds from the same tree; anything else that
would draw stops visibly.

Tasks: [progress/m0-foundations.md](progress/m0-foundations.md)

## M1: Menu on screen (done)

Goal: the main menu draws and responds through the new renderer.

Done when: the Swiff menus draw with their fonts, bitmaps and map previews, the loading screen
shows, and the intro videos play or are skipped cleanly.

Tasks: [progress/m1-menu.md](progress/m1-menu.md)

## M2: A map renders (done)

Goal: fly over Dalian Plant.

Done when: a map loads and draws with the camera from `IRenderView`: terrain, static meshes, sky
and lightmaps. Rough but correct, at a usable frame rate. Unported geometry types stop visibly or
draw placeholders.

Tasks: [progress/m2-map.md](progress/m2-map.md)

## M3: Native base (done)

Goal: the renderer's own material system and GPU scene, with retail content imported into them.

Done when: static, bundled and skinned meshes draw from a persistent GPU scene, culled and
LOD-selected on the GPU and drawn with indirect draws, with native PBR materials (metal/roughness,
linear) that the retail import layer builds when the content loads. An engine adapter replaces the
`ObjectDrawer`: it keeps the calls the engine relies on and hands the scene a per-frame update, and
no retail draw half, sort or occluder runs for meshes. Distance levels of detail are generated at
import; retail's distance LODs are not used, and its environment maps are not loaded. Skinned meshes are skinned in the scene's vertex
shader from the bone matrices the engine computes. The terrain draws with its own native material, still on the
retail patch geometry. No native system names a retail concept (the layering rule, README). Several
maps draw, validation-clean, and a map reload works. Trees are not drawn yet: every vanilla tree is
overgrowth (M5).

Tasks: [progress/m3-native-base.md](progress/m3-native-base.md)

## M4: Terrain (done)

Goal: our own GPU-driven heightfield renderer.

Done when: the terrain is drawn from the level's heightmaps (the primary and the secondary ring, as
the engine's heightmap cluster holds them for physics), as height regions at mixed resolution with
no cracks where they meet, with CDLOD: its nodes culled and their levels chosen on the GPU by a
quadtree walk per view, and drawn with one indirect draw of a shared grid. Near the camera it is
drawn at the heightmap's full resolution, so roads, decals and the physics ground agree with it.
Normals are computed from the heights on the GPU. The M3 terrain surface's shading is unchanged
apart from the layers' far values; its inputs become whole-terrain textures sampled by world
position, which the retail import stitches from the patches' maps (lightmaps included), so the
native terrain knows no patches. Retail's patch geometry, its LOD tables and its CPU culler are out
of the Vulkan build.

Tasks: [progress/m4-terrain.md](progress/m4-terrain.md)

## M5: World complete (done)

Goal: everything else visible in a map draws, except weather.

Done when: the trees draw as persistent GPU-scene instances where the level places them (every
vanilla tree is a placed object whose collision physics uses, so the trees are not generated), with
the foliage shading model and far levels that end in impostors; the undergrowth is scattered on the
GPU, not by retail's per-cell CPU placement; roads draw into a ground overlay that the ground shades
with its own inputs; decals are clustered, projected onto any surface that accepts them; particles
are simulated, sorted and drawn on the GPU, first-person ones included; and water draws with its own
surface material. All of it through the native materials and the GPU scene, made GPU-resident
first: the CPU hands it changes only, the GPU decides what draws and sorts every blended draw, and
compute can add instances to it. On several maps, with
retail's draw units for these systems out of the Vulkan build. Weather (storms, lightning and rain)
is out of scope: its pass stays logged and skipped.

Tasks: [progress/m5-world.md](progress/m5-world.md)

## M6: Retail finish (done)

Goal: everything retail shows draws through native systems, a full session works, and no Direct3D 9
is left in the Vulkan build.

Done when: every effect retail draws in a session draws natively, at least as well as retail; HUD,
nametags and video options work; a map reload and a reconnect work; a stability run passes; and the
D3D9 draw layer, the D3D9 stand-in (`D3D9Off`) and the texture bridge are out of the Vulkan build.
The exact list, the run's length and its configuration are set when M6 starts, from a census of
what the Vulkan build still skips.
Amended 2026-12-03: the reconnect and the stability run left with the session task (M6.13), which
the owner dropped; the owner's networked play with bots on the Vulkan build covers both. The scripted
checks kept are the single-player reload and the close's fly-overs, walks and firefight (M6.19).

What retail shows is drawn by the final native systems, never by retail-shaped stopgaps (the
layering rule): M7 builds on them rather than replacing them.

- **Sun shadows**: cascaded shadow maps near the camera, through the per-view culling and the
  heightfield walk the shadow views were left for (M4 decision 7, M5); beyond the last cascade the
  lightmaps' baked sun visibility (retail's green channel) as a far shadow mask. Moving objects cast
  no shadow beyond the cascades. The cascades replace the lightmap's sun shadow near the camera (M3
  decision 13) and the bundled meshes' sun factor.
- **Point lights** clustered on the GPU in M5's froxel grid, replacing retail's per-object light
  gathering: muzzle flashes, explosions, vehicle lights, and the placed lamps. Every light lights
  every surface at runtime and may cast a cube shadow within a per-frame budget; the lamps' baked
  share in the lightmaps' red channel is used only beyond their fade distance, like the sun's far
  mask. Physically modelled (inverse square, sphere lights, the sun's BRDF), intensities calibrated
  to retail's ratio to the sun.
- **Fog and the draw range.** The air function M5 left on every surface gets an analytic
  exponential height fog, which the retail layer converts from `Sky.con`'s fog and view distance
  (about retail's distances, a height falloff the main change). The range ends on a sphere around
  the camera, as the culling and the water already do, not on the projection's far plane: retail's
  flat far plane shows more at the view's edges than at its centre. The projection's far plane
  moves out so it never cuts inside the range, and the fog leaves little contrast by its end. The
  far plane the engine reads stays as retail sets it (README decisions, 2026-11-28).
- **The flare and the glows**: the sun flare with its occlusion, and the additive coronas and glow
  objects retail fades by visibility.
- **Anti-aliasing**, chosen when M6 starts (the GPU scene already keeps the previous transforms for
  motion vectors).
- **The 2D halves** (Swiff menu, fonts, movies, HUD, nametags) draw through the graphics layer
  directly. The menu stays Swiff: the RmlUi front end (`ui-rmlui`) is not ready.
- **The removal** comes last, in four steps and a link (decision 9): the renderer creates and
  presents its own Vulkan device instead of the D3D9 stand-in; the 2D halves set their own state and
  shader parameters instead of reading them back from the D3D9 state and the retail effects;
  code-made textures (Swiff, fonts, video, `create2DOrVolumeTexture`, `createCubeTexture`) are made
  as `gfx::Texture`s; loading creates no D3D9 resource and compiles no effect. Then
  `BF2_REND_VK_REPLACED` (`RendVk.cmake`) lists `DiceEffect`, `Effect`, `FXParameter`,
  `ShaderManager`, `Ra/`, `StateManager`, `RenderQueues`, `PostProductionFrameWork` (listed since
  M6.10, which ported what it drew in a session), `BufferManager` and `TextureManager`'s draw-layer
  parts, with D3DX and the effect compiler gone, until the Vulkan build links without them, without
  the stand-in and without DXVK.

Kept as they are: retail's lightmaps as baked inputs (their occlusion, and their baked point light
beyond the lamps' fade distance), the sky dome, the instances' sun and sky visibility for content
without lightmaps, the manual exposure.
Occlusion culling moves here from M7 only if the frame budget's runs need it (they did not, M6.11).

Tasks: [progress/m6-retail-finish.md](progress/m6-retail-finish.md)

## M7: New look (planned)

Goal: the look we want, physically based, leaving room for time of day, weather, volumetrics and
distant terrain later.

Done when: the visual direction is settled and the pieces below are in. The exact list is decided
when M7 starts; it may split into two milestones then.

- **Baked lighting, our own** (owner decisions, 2026-12-01). The lightmaps and probes store how
  much light can arrive, never the sun's light itself: direct light stays at runtime (M6's cascades
  and clustered lights).
  - *The bake* is run offline by the mapper on the GPU (hardware ray queries required; the frame's
    "no ray tracing" is a runtime limit), as a headless mode of the renderer, so it uses the game's
    own import and materials: a command-line tool first, which also bakes the existing maps, and
    BF2Editor calling the same code later. Its output is versioned and keyed by a hash of its
    inputs; a map without a current bake falls back to retail's lightmaps through the retail layer.
  - *Two parts*: a geometry bake (sky visibility and occlusion, valid for any sun or sky) and a sun
    bake (the sun's bounce and the far shadow mask). The sun is fixed at runtime but placed by the
    mapper, in a native per-map lighting file that the retail layer fills from `Sky.con` for
    retail maps; moving it redoes only the sun bake. Each map keeps its own mood.
  - *Directional*: sky visibility and bounce as L1 spherical harmonics per texel, so normal maps
    show in shade, relit at runtime by the sky's light and the sun's colour.
  - *Local lights* stay at runtime (M6.7): the bake stores no light of theirs, only the far fallback
    that retail's red channel gives in M6, baked from the same lamps; their bounce is left out of the
    first bakes. Maps re-author their lights as native placed lights later. Vanilla levels place
    lights only as the small lamps the glow bundles carry (up to 107 per level, M6.1).
  - *A sparse probe volume* for everything not lightmapped (vehicles, soldiers, foliage, particles,
    later volumetric fog), with leak prevention: interiors matter, replacing the bundled meshes'
    chosen sky visibility under a roof.
- **Ambient occlusion** (GTAO) on top of the baked occlusion, for contact and moving objects,
  without darkening twice; it needs normals, so the normal prepass or visibility buffer is decided
  with it.
- **Reflections**: box-projected local probes scaled by the baked light (interiors), screen-space
  reflections over them and the sky cube.
- **Auto exposure**: with physical units an interior sits several stops below the sunlit outside.
  With it the lights move from retail-calibrated to real-world intensities (lamps and muzzle
  flashes are invisible against the sun at a fixed exposure), which night needs too.
- **A physical sky and atmosphere** replacing the sky dome: the sun's light at the ground and the
  sky's light from it, aerial perspective through the air function on top of M6's height fog, each
  map's mood from tunable aerosols and tints, fitted to its retail sky; the dome's clouds as a cloud
  layer until volumetric clouds.
- **Draw distance**: static content draws beyond retail's range with far representations; moving
  objects draw to the full-update radius and fade there (README decisions, 2026-11-28; the engine
  clamps that radius to 200..2000 m in `ObjectManager::updateObjects` and updates less often beyond),
  checked with moving objects after finding out whether the server sends clients the state of far
  objects at all. M5.12's crossfade is retuned under the haze.
- **Occlusion culling**: two-phase against a depth pyramid, with per-cluster culling or a
  visibility buffer decided alongside it (unless M6 needed it first).
- **Materials**: roughness widened at import by the normal map's variance within each mip
  (Toksvig), so bumpy detail reads rough at a distance and distant highlights stop shimmering; and
  optional per-material overrides, so content that ships its own PBR maps (an ORM texture, a mask)
  replaces the converted values of decision 11 while retail content keeps its conversion. The
  foliage surface's forward-scattering lobe.
- **Water interaction** (boat wakes, splashes, ripples round swimmers) as a small local simulation
  that follows the camera and vehicles and adds to M5.11's FFT normals, and whether the water surface
  may move, which needs a mask for the water inside boat hulls.

Room left for later, not planned: time of day (the geometry bake does not depend on the sun; the far
shadow mask gives way to heightfield and cached far shadows), weather, volumetric light, fog and
clouds (sampling the probe volume and the froxel grid), and distant terrain.

## Milestone numbers before 2026-11-27

The plan was renumbered when M3 started (README, decisions). Older references in code, log lines
and the closed milestone files use the old numbers: old M3 (world complete) is split between M3
(bundled and skinned meshes) and M5 (everything else), old M4 (new look) is M6, and old M5
(playable) is M7. Log lines and comments are retagged when the code they sit in is next changed.

## Milestone numbers before 2026-12-01

M6 and M7 were swapped when M5 closed (README, decisions): M6 is now the retail finish (what retail
shows, drawn natively, and no D3D9), M7 the new look. References written before 2026-12-01 to M6's
shadows, point lights, fog, draw range, flare and anti-aliasing still hold; those to M6's baked
lighting, ambient, physical sky, draw distance, occlusion culling and reflections mean M7, and
those to M7 (the 2D halves, HUD and D3D9 removal) mean M6. They are retagged when the code they sit
in is next changed.
