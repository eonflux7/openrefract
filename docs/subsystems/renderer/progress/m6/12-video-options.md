# M6.12 Video options

Status: see the [index](../m6-retail-finish.md). After M6.4, M6.6, M6.7, M6.11.

## Scope

Each video option drives the native systems (M6.1's table).

- Shadows (index 4) set the cascades' count, size and reach, or off; lighting (index 3) the lights'
  range and count and the per-frame budget of shadow faces; filtering (index 7) the samplers' anisotropy; anti-aliasing retail's sample
  counts onto off, SMAA, SMAA T2x and temporal; view distance and geometry what the native systems scale.
- What has no native counterpart is listed in the notes.

## Done when

Every option changes what its notes say, from the menu and the console, at once or after the
reload it needs.

## Notes

### 2026-12-03 — mapped

The retail layer reads the options each frame before the scene opens (`Adapter/VideoOptions.cpp`,
`videoOptionsUpdate`) and hands each one that changed to its native system. Owner decisions (README,
2026-12-03): what the menu already offers is mapped, nothing is added to the movie; the anti-aliasing
list reuses existing localisation keys; an environment variable pins its setting.

| Option | Values | Native setting |
| ------ | ------ | -------------- |
| 4 dynamic shadows | 0 / 1 / 2 / 3 | sun cascades off; 3 × 1024² to 150 m; 4 × 1536² to 175 m; 4 × 2048² to 200 m (`shadow::setQuality`) |
| 3 dynamic light | 0 / 1 / 2 / 3 | lights low (none listed), medium, high, high (`lights::setQuality`); ultra stays `BF2_REND_VK_LIGHTS=ultra`, outside the measured budget |
| 1 geometry | 1 / 2 / 3 | the pixel cull's minimum radius 6 / 4 / 2 pixels (`gpuscene::setMinPixels`), beside the engine's own cull constants |
| 7 texture filtering | 1 / 2 / 3 | anisotropy capped at 1 / 4 / each sampler's own, 4 to 16 (`gfx::Device::setAnisotropyCap`, samplers replaced in place) |
| anti-aliasing | Off / Low / Medium / High | off / SMAA / SMAA T2x / temporal (`aa::setMode`) |

- **The anti-aliasing list.** In the Vulkan build `VideoOptions.cpp`'s list is "Off", "Low", "Medium",
  "High" (the content's `VIDEOSETTINGS_` keys; a name without one shows as the raw key), each with a
  no-multisample descriptor. A profile's retail value (`8Samples`) is not in it and falls back to the
  first entry, Off; the retail build does the same with "Medium". Issue #60's policy already makes the
  change live while no game is loaded.
- **The console.** The profile's `Video.con` is the console's `VideoSettings.set*` rows; they reach the
  renderer through the same apply. `renderer.antiAliasing` still sets the mode at any time; the menu
  changes it again only when its own entry changes.
- **Pinning.** `BF2_REND_VK_SHADOWS`, `_LIGHTS`, `_CULL_PIXELS`, `_ANTI_ALIASING` and the new
  `_ANISOTROPY=<0..16>` (0 uncapped) fix their setting; the option's change is logged as ignored.
  `play.sh` no longer sets the anti-aliasing (the owner's profile was set to Medium, SMAA T2x, its
  old default).
- **Not mapped.** Terrain, effects and texture act through the engine's own systems as before (M6.1's
  table); lighting (the shader path, index 2) has no counterpart; view distance scale is the engine's.
- **In a game.** Retail applies nothing while a game is loaded (the menu asks for a restart); unchanged.

Checks (run `20261203-005827-vo-menu`, a scratch script: the video page, geometry, dynamic shadows,
dynamic light and texture filtering set to Low and anti-aliasing to Medium, Apply, the saved message,
then single player): the list shows Off / Low / Medium / High; on the map `shadows: 3 cascades of
1024 squared to 150 m`, `lights: atlas 2048x2048 ... 8 slots`, `geometry 1 (6 pixels)`,
`anisotropy capped at 1`, `anti-aliasing: smaa-t2x`; validation 0/0.

