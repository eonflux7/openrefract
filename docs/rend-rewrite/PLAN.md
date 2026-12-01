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

## M5: World complete (active)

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

## M6: New look (planned)

Goal: the look we want.

Done when: clustered lighting for point lights on M5's froxel grid (replacing retail's per-object
light gathering), two-phase occlusion culling against a depth pyramid (moved from M3), with
per-cluster culling or a visibility buffer decided alongside it, cascaded shadows, ambient
occlusion, anti-aliasing, fog, glow and the sun flare, a physical sky and atmosphere with clouds
(replacing the sky dome), reflections (screen-space over the captured sky cube, with local probes
and ray tracing unlikely, since the renderer targets mid-budget PCs), and tonemapping are in, and the visual
direction is settled. The exact list is decided when M6 starts. Also to decide then: water
interaction (boat wakes, splashes, ripples round swimmers) as a small local simulation that follows
the camera and vehicles and adds to M5.11's FFT normals, and whether the water surface may move,
which needs a mask for the water inside boat hulls. M6 also
decides what replaces the retail baked lighting, if anything: keeping retail's lightmaps (with
their sun shadow giving way to the cascaded shadows), our own bake tool, or runtime global
illumination. It also sets the draw distance together with the fog; the fog itself is decided
then. The engine reads the render view's far plane: the client updates objects fully only within
far plane / fov * 0.5, clamped to 200..2000 m (`ObjectManager::updateObjects`), and less often
beyond. The planned approach (README, decisions): the far plane the engine reads stays as retail
sets it; static content (terrain, static meshes, vegetation) draws further, with far
representations (M5's impostors, or merged meshes) where retail's lowest levels of detail are too
heavy at range; moving objects draw out to the full-update radius and fade there instead of
stepping.
M5 leaves the hooks (M5 decision 12): every native surface calls one air function on its lit colour
(premultiplied for blended draws), which returns its input until M6, and each view's cull takes a
range, set from retail's far plane until M6. M6 fills both: the fog model (lead idea: analytic
exponential height fog, later aerial perspective from the physical sky and volumetric fog on the
froxel grid), the retail layer's conversion of `Sky.con`'s fog and view distance into it (about the
retail distances, with a height falloff as the main change to the look), and the view's range
where the haze leaves a few percent of contrast. The haze should hide moving objects by the
full-update radius, so they are not seen to stop updating; statics show beyond it through the haze.
M5.12's crossfade is retuned under the haze.
Checked with moving objects, after finding out whether the server sends clients the state of far
objects at all.
Materials, beside the look (2026-12-01, M5 notes on the plastic look): roughness widened at import
by the normal map's variance within each mip (Toksvig), so bumpy detail reads rough at a distance
and distant highlights stop shimmering; and optional per-material overrides, so content that ships
its own PBR maps (an ORM texture, a mask) replaces the converted values of decision 11 while retail
content keeps its conversion.

## M7: Playable (planned)

Goal: a full session works without problems, and no Direct3D 9 is left in the Vulkan build.

Done when: HUD, nametags and video options work; a map reload and a reconnect work; a stability
run passes; the 2D halves (menu, fonts, movies, HUD, nametags) draw through the graphics layer
directly; and the D3D9 draw layer, the D3D9 stand-in (`D3D9Off`) and the texture bridge are out of
the Vulkan build. The run's length and configuration are set when M7 starts.

The removal is the last task of M7, once nothing draws through the D3D9 layer: the 2D halves set
their own shader parameters instead of reading them back from the retail effects, code-made
textures (Swiff, fonts, video, `create2DOrVolumeTexture`, `createCubeTexture`) are made as
`gfx::Texture`s, the `Renderer` object's device side calls no D3D9, and `BF2_REND_VK_REPLACED`
(`RendVk.cmake`) lists `DiceEffect`, `Effect`, `FXParameter`, `ShaderManager`, `Ra/`,
`StateManager`, `RenderQueues`, `PostProductionFrameWork`, `BufferManager` and `TextureManager`'s
draw-layer parts, with D3DX gone, until the Vulkan build links without them and without the
stand-in. Ports in M3 to M6 add no new dependency on these files.

## Milestone numbers before 2026-11-27

The plan was renumbered when M3 started (README, decisions). Older references in code, log lines
and the closed milestone files use the old numbers: old M3 (world complete) is split between M3
(bundled and skinned meshes) and M5 (everything else), old M4 (new look) is M6, and old M5
(playable) is M7. Log lines and comments are retagged when the code they sit in is next changed.
