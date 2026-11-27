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

## M2: A map renders (active)

Goal: fly over Dalian Plant.

Done when: a map loads and draws with the camera from `IRenderView`: terrain, static meshes, sky
and lightmaps. Rough but correct, at a usable frame rate. Unported geometry types stop visibly or
draw placeholders.

Tasks: [progress/m2-map.md](progress/m2-map.md)

## M3: World complete (planned)

Goal: everything visible in a map draws.

Done when: bundled and skinned meshes, overgrowth and undergrowth, roads, decals, particles and
water all draw, on several maps.

## M4: New look (planned)

Goal: the look we want.

Done when: HDR with tonemapping, cascaded shadows, ambient occlusion, anti-aliasing, fog and glow
are in, and the visual direction is settled. The exact list is decided when M4 starts. It also
decides whether a persistent GPU scene (GPU culling and indirect draws) replaces the retail
per-frame draw walks, unless M2.11's frame times force it earlier (README, decisions).

## M5: Playable (planned)

Goal: a full session works without problems.

Done when: HUD, nametags and video options work; a map reload and a reconnect work; a stability
run passes. The run's length and configuration are set when M5 starts.
