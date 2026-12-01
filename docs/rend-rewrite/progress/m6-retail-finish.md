# M6: Retail finish

Goal and done condition: see [PLAN.md](../PLAN.md).

Each task has a file in [m6/](m6/) with its scope, its done condition and its notes. Status lives
only in the table below: `todo`, `active`, `done` or `dropped`. Tasks are listed in the order they
are worked; "After" names the tasks whose results each one builds on, as its scope states, so a
task can move as long as those come first.

The tasks after the census are set from its results, once the design is settled with the owner.

## Tasks

| ID    | Task                                    | Status | After |
| ----- | --------------------------------------- | ------ | ----- |
| M6.1  | [Finish census](m6/01-finish-census.md) | done   |       |

## Decisions

None yet; they are settled after M6.1. The full entries, dated, go in the
[README's decisions](../README.md#decisions); tasks cite them by number.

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
