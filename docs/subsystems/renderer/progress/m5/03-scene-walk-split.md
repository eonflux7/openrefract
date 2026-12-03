# M5.3 Scene walk split

Status: see the [index](../m5-world.md). After M5.2.

## Scope

M5.2's scene walk (`Adapter/SceneWalk.cpp`) finds the scene's changes by visiting every object in
the object manager's grids each frame and comparing it with what it last handed over. Its cost
grows with every object on the map, while almost all of them never change: on Dalian Plant it walks
1,790 objects and 646 geometries a frame to find 0 to about 20 changed transforms, 0.19 ms at the
median in Release (Karkand 0.28, FuShe Pass 0.38), and the CPU's median rose by that much over
M4.7's. M5.5's trees (up to 2,515 placed objects a map, none of which move) would make it dearer
still. The walk's cost should follow what can change, not what exists.

- **Measure first.** On the three M4.7 maps: how many walked objects are in the object manager's
  update lists (`m_updateObjects`, objects whose simulation runs each tick; `m_frameUpdateObjects`,
  those with a per-frame update), and how the walk's time splits between them and the rest. If the
  dynamic set is not much smaller than the whole, the approach below is reconsidered before
  building.
- **Walk what can change.** Each frame the walk syncs the objects in either update list (from their
  roots down, as now) and the objects the engine's frustum walk visited this frame (their lod and
  fade, which the engine just touched). Everything else, registered once, is skipped.
- **Persistent hidden state.** Today an instance no sync showed this frame is hidden, which is how
  the walk notices an object leaving the grid or going under a hidden parent. With objects skipped
  that would hide them, so each instance keeps the verdict of its object's last sync, and only a
  sync changes it. How an object that leaves the grid without being destroyed (a picked-up kit) is
  noticed is found in the engine and recorded.
- **A safety net for the rest.** A static object can still change from outside: a game mode's
  `setPosition`, a visibility flag set by something else, the cull constants changed from the
  console. The skipped objects are re-checked round robin, a fixed share each frame (about 1/32), so
  such a change shows within a bounded delay instead of never. The share is set from the
  measurement.
- **A check mode** (`BF2_REND_VK_WALK_CHECK=1`): after the split walk, the full M5.2 walk runs and
  logs every object whose hand-over would have differed, with its class and what differed.
- The engine's frustum walk stays as it is: the engine animates, pushes transforms and updates
  decals through it.

## Done when

The check mode reports no misses beyond the safety net's delay on `firefight` (bots, vehicles,
kits), the three fly-overs and `scene-views`; the fly-overs' captures match M5.2's baselines; the
walk's Release time and the CPU's median are recorded against M5.2's, with the walk's time
following the dynamic set rather than the object count; validation-clean.

## Notes

### 2026-11-30 — why

Raised by the owner after M5.2's frame times: the GPU-resident scene was meant to take CPU work
away, and the CPU's median rose instead. GPU-residency removed every per-instance cost (culling,
levels, bins, the transparent sort); what rose is change detection, which this engine leaves to the
renderer because objects write their matrices in place and tell nobody. Dirty marks in the engine's
object code were rejected in M5.2 (hooks outside the renderer, and matrices changed in place would
still be missed); the engine's own update lists give the dynamic set without touching it.

### 2026-11-30 — measured

M5.2's walk with its roots split three ways, each timed apart (Release, the three fly-overs with
captures, run p50 / max per frame):

| Map     | Roots | Dynamic roots (objects) | Visited roots (objects) | Rest roots (objects) | Query | Dynamic | Visited | Rest |
| ------- | ----- | ----------------------- | ----------------------- | -------------------- | ----- | ------- | ------- | ---- |
| Dalian  | 1,374 | 60 (366)                | 136 / 537 (144 / 565)   | 1,178 (1,280)        | 0.04  | 0.04    | 0.01    | 0.09 |
| Karkand | 2,006 | 85 / 91 (404 / 449)     | 175 / 274 (186 / 294)   | 1,744 (1,771)        | 0.06  | 0.05    | 0.02    | 0.17 |
| FuShe   | 3,671 | 121 / 127 (556 / 601)   | 297 / 535 (309 / 577)   | 3,252 (3,257)        | 0.12  | 0.07    | 0.02    | 0.23 |

The dynamic roots are the roots of `m_updateObjects` (100 to 216 objects; `m_frameUpdateObjects`
was empty on all three); "visited" are the roots of the objects the engine's walk visited that are
not dynamic. The dynamic set is 3 to 4 % of the roots and 15 to 20 % of the objects, and the rest
plus the grid query was 0.13 to 0.35 ms of the walk's 0.24 to 0.58 (the instrumented build), so the
split went ahead as scoped.

### 2026-11-30 — built and checked

Built as scoped, with what the check mode found along the way (`Adapter/SceneWalk.{h,cpp}`; the
README's GPU scene section, "GPU-resident (M5.2)", describes it):

- **Due each frame:** the roots of the update lists' objects and of the objects the engine's walk
  visited, the next frame again the roots that were dynamic or whose sync changed the scene, one of
  32 sweep buckets, and at a refresh every root without a record. The update lists are read through
  two read-only accessors added to `ObjectManager` (`updateObjectsView`,
  `frameUpdateObjectsView`, `[CHOSEN, not recovered]`, no layout change).
- **Parked vehicles.** The first check runs logged parked vehicles (`jep_nanjing`, `ustnk_m1a2`,
  `jep_paratrooper` and others): their joints differed for whole sweep periods. Two causes. The
  walk synced an object's geometries before walking its children, so a bundled mesh read its parts'
  matrices before their push recomputed them: harmless when every frame was walked (one frame
  late), a whole period late with a sweep. Geometries are now synced after the objects below them.
  And a root whose sync changes the scene is synced again the next frame
  (`gpuscene::changeCount`, new), so what keeps changing outside the update lists keeps being
  synced while it does.
- **Leaving the grid.** An object leaving the grid while still alive is either taken under another
  object (a picked-up kit: the soldier's tree shows it, and each instance remembers the root that
  last showed it, so the kit's old record does not hide it) or goes to the object cache, which
  unregisters it: a root synced again from the last frame (dynamic, or changed) that is no longer
  registered has its instances hidden at once. Records of roots no longer in the grids go at the next refresh.
- **The sweep** first took a share of a list sorted by pointer, so a root could drift between
  passes (differences of 35 to 37 frames); it now buckets the roots by object id, refreshed every 32
  frames, so each root is reached exactly every 32 frames.
- **The visited set is needed.** With it left out (a `[TEMP]` switch, since removed), in-view
  `glow3` meshes kept a stale sun visibility for up to 31 frames: the engine's draw updates a
  bundled mesh's height over the ground. With it, the only differences left were three
  `barrel_blue` that appeared out of view and were registered at the next refresh (30 frames).
- **The check mode** (`BF2_REND_VK_WALK_CHECK=1`) runs the full walk after the split one inside a
  dry run of the scene (`gpuscene::beginDryRun`, new: every setter compares and reports instead of
  changing) and logs each object whose hand-over differs for more than 33 frames (the sweep's
  period and the frame the difference began in), with the counts `scene walk check differs` and
  `longest`.

**Check.** With the final build, `BF2_REND_VK_WALK_CHECK=1` on the three fly-overs, `scene-views` and
`firefight` (bots, vehicles, kits; 288 s): no object differs beyond the sweep's delay; the longest
difference is 30 frames on Dalian Plant (31 in `firefight`, at most 13 differing hand-overs in a
frame) and none on Karkand and FuShe Pass. The fly-overs' captures match the baselines (max 0.2 on
Dalian and Karkand; 1.4 on FuShe Pass, under the threshold of 6, which a run of the
same build also gave before this task's last changes). Validation 0 errors and 0 warnings on every
run.

Frame times, Release, each fly-over without captures and with `exec game.lockFps 0`, the path from
`spawn-screen` on (`frametimes.py --skip loading,loaded,menu,quit`), against M5.2's table (ms, p50 /
p95 / p99 / max):

| Map, path           | Interval                    | CPU                         | GPU                       | Scene walk p50 |
| ------------------- | --------------------------- | --------------------------- | ------------------------- | -------------- |
| M5.2 Dalian         | 1.08 / 1.69 / 2.14 / 5.37   | 0.54 / 0.99 / 1.56 / 4.29   | 0.96 / 1.52 / 1.97 / 2.59 | 0.19           |
| M5.3 Dalian         | 1.17 / 1.75 / 2.05 / 3.94   | 0.53 / 0.85 / 1.12 / 3.85   | 1.06 / 1.62 / 1.88 / 2.48 | 0.13           |
| M5.2 FuShe          | 1.08 / 1.40 / 1.55 / 3.31   | 0.85 / 1.18 / 1.46 / 3.22   | 1.01 / 1.30 / 1.37 / 1.54 | 0.38           |
| M5.3 FuShe          | 1.17 / 1.65 / 2.15 / 3.14   | 0.73 / 1.22 / 1.65 / 2.99   | 1.04 / 1.52 / 1.64 / 1.92 | 0.23           |
| M5.2 Karkand        | 1.07 / 1.66 / 2.19 / 4.16   | 0.70 / 1.29 / 1.77 / 3.12   | 0.95 / 1.42 / 1.83 / 2.52 | 0.28           |
| M5.3 Karkand        | 1.08 / 1.57 / 2.13 / 13.25  | 0.55 / 0.91 / 1.06 / 12.33  | 0.94 / 1.47 / 1.77 / 2.49 | 0.15           |

The walk's median falls by 0.06 to 0.15 ms and the CPU's by 0.01 to 0.15 ms. The walk now syncs
259 / 340 / 553 roots a frame at the median (556 / 684 / 1,013 objects, against 1,790 / 2,370 /
4,130), so its cost follows the dynamic set and the view rather than the object count: in a
fly-over most of what is in view is visited, and the visited roots are now the larger part. The
interval and GPU columns are within the runs' spread (the GPU work did not change). Karkand's one
frame of 13.25 ms is a world-half frame of 11.9 ms in the CPU parts, as M5.2's 14.2 ms one.

A further step, not taken: a visited root whose tree holds only static meshes changes nothing in
the engine's draw (the lightmap load is the sync's too), so the visited set could be limited to
trees with bundled or skinned meshes; the check mode would show what that misses.
