# M4.7 Close

Status: see the [index](../m4-terrain.md). After every other M4 task.

## Scope

On Dalian Plant, FuShe Pass and Strike at Karkand, with bots and vehicles:

- the scripted fly-overs, validation-clean with synchronization validation;
- new ground-level close-ups added to the fly-overs: at eye height on slopes and along roads,
  walking and turning, to check the full-resolution near field, the ground against roads and
  objects, and level-of-detail popping;
- Release frame times against M3.13's, with the terrain's GPU and CPU parts listed, and the
  terrain's GPU memory against M4.1's budget;
- a map reload, leaving no terrain resources behind;
- the menu over the scene;
- the D3D9 flavour still builds.

## Done when

All of the above pass and the milestone summary is written.

## Notes

### 2026-11-30 — done

Runs: single player (`--singleplayer-map`, 16 players with bots), 1280x800, RTX 2060, warm effect
cache, through `tools/rendvk/run.py`. Every run ended with exit 0, without a `[FRONTIER]` or a
crash.

**Ground-level close-ups.** The three fly-overs gain three phases before the menu: `slope-walk`,
`slope-turn` and `road-walk`, at eye height (1.8 m over the cluster's heights, sampled every 4 m and
merged where the ground is straight), with captures at each walk's start and end and on the slope
looking back. Dalian Plant climbs the west hillside's 50 to 65 degree bank; FuShe Pass and Karkand
walk down a 35 to 68 degree hillside (walking up one, the view showed only the slope); each turns
fully at the walk's end. The road walks follow the compiled roads' origins (`CompiledRoads.con`):
the plant's reactor roads, FuShe Pass's valley roads and Karkand's streets. Roads draw from M5,
so "the ground against roads" is the ground where the roads lie; the statics and vehicles on it
sit on it in the captures, with no gap or sunken base in sight. A first run found that a `capture` is taken at the next present: the
slope walk's camera jump right after `long-shallow` landed in that capture. The scripts wait two
frames before the jump (README, Fly-over).

**Synchronization validation** (RelWithDebInfo, `BF2_REND_VK_VALIDATION=1`, sync validation with
full validation, `BF2_REND_VK_GROUND_CHECK=1`), on the final code:

| Run                   | Presents | Validation  | Ground check (frames; off the ground; cracks)               | At unload                                         |
| --------------------- | -------- | ----------- | ----------------------------------------------------------- | ------------------------------------------------- |
| Dalian Plant fly-over | 11,262   | 0 / 0       | 9,024; 0 of 214 M vertices, 0 of 218 M triangles; 0 of 49 M | 0 instances, regions and tree released            |
| `reload.txt` (Dalian) | 6,003    | 0 / 0       | 1,795; 0; 0                                                 | the same, at both unloads                         |
| FuShe Pass fly-over   | 8,063    | 0 / 0       | 5,821; 0 of 111 M, 0 of 117 M; 0 of 25 M                    | the same                                          |
| Karkand fly-over      | 8,144    | 0 / 0       | 5,907; 0 of 77 M, 0 of 144 M; 0 of 6.6 M                    | the same                                          |

Every frame's node list matched the CPU's selection; the worst triangle was 0.8 mm off and the
worst crack 0.2 mm. The captures are now the fly-overs' baselines (the M4.5 retail-terrain one is
kept beside them as `flyover-m4.5-retail`), and the final run matched them (max 0.1); the reload
matched its own (max 1.4). Sheets: the run directories
`~/games/openbf2/agent/runs/20261130-111240-m4.7-final`.

**The map reload.** The heights, the stitched maps and the surfaces were released at unload
(M4.6), but the ground's quadtree (node table, node lists and the check's buffers) was only dropped
at the next world frame after the heightfield changed, so it outlived its level through the menu
until the next load. `ground::releaseTree`, called by the import's `terrainRelease` with the
heights, drops it at unload now; every unload logs "regions released" and "tree released".

**Terrain GPU memory**, from the load lines, against M4.1's 64 MB target (decision 3):

| Map          | Heights and normals | Stitched maps | Total   |
| ------------ | ------------------- | ------------- | ------- |
| Dalian Plant | 11.5 MB             | 31.2 MB       | 42.7 MB |
| FuShe Pass   | 11.5 MB             | 31.2 MB       | 42.7 MB |
| Karkand      | 6.0 MB              | 9.2 MB        | 15.2 MB |

The ground's own buffers add about 0.2 MB (2,045 nodes of 48 bytes, the node list and the grid's
indices). Heights and normals take 11.5 MB where M4.1 estimated 6.2: the normals are RG16F with their
full mip chain (M4.5), not 2 bytes without mips.

**Frame times**, Release (`out/build/rend-vk-release`, validation off), each fly-over without
captures and with `exec game.lockFps 0`, as in M3.13. A new timing span times the ground's draw
inside the scene pass (`CommandList::beginTiming`, written like a pass; README, Fly-over). Times in
ms, p50 / p95 / p99 / max; "M3.13 path" is M3.13's phases (`--skip
loading,loaded,menu,quit,slope-walk,slope-turn,road-walk`), "with walks" adds the new ones:

| Map, path              | Frames | Interval                   | CPU                        | GPU                       |
| ---------------------- | ------ | -------------------------- | -------------------------- | ------------------------- |
| M3.13 Dalian           | 6,378  | 0.55 / 1.14 / 1.42 / 12.82 | 0.27 / 0.56 / 0.87 / 11.33 | 0.45 / 0.90 / 1.11 / 2.01 |
| Dalian, M3.13 path     | 6,378  | 1.01 / 1.68 / 2.19 / 21.20 | 0.39 / 0.81 / 1.14 / 16.59 | 0.88 / 1.53 / 1.83 / 2.38 |
| Dalian, with walks     | 8,351  | 1.13 / 1.74 / 2.18 / 21.20 | 0.42 / 0.86 / 1.24 / 16.59 | 0.99 / 1.56 / 1.82 / 2.38 |
| M3.13 FuShe            | 3,562  | 0.66 / 1.14 / 1.32 / 12.55 | 0.44 / 0.73 / 1.18 / 10.04 | 0.56 / 0.84 / 0.88 / 1.61 |
| FuShe, M3.13 path      | 3,562  | 1.14 / 1.61 / 1.80 / 26.60 | 0.52 / 0.87 / 1.17 / 25.66 | 0.92 / 1.49 / 1.58 / 2.31 |
| FuShe, with walks      | 5,145  | 1.12 / 1.60 / 1.81 / 26.60 | 0.50 / 0.88 / 1.19 / 25.66 | 0.91 / 1.46 / 1.56 / 2.31 |
| M3.13 Karkand          | 3,440  | 0.71 / 1.17 / 1.46 / 12.43 | 0.38 / 0.50 / 0.88 / 11.38 | 0.61 / 0.87 / 1.12 / 1.74 |
| Karkand, M3.13 path    | 3,440  | 0.98 / 1.60 / 2.17 / 3.25  | 0.44 / 0.74 / 1.00 / 2.90  | 0.81 / 1.26 / 1.91 / 2.68 |
| Karkand, with walks    | 5,436  | 0.97 / 1.55 / 1.97 / 12.90 | 0.41 / 0.69 / 0.97 / 11.84 | 0.79 / 1.09 / 1.62 / 2.68 |

The terrain's parts, with walks (GPU p50 / p95 / p99 / max; CPU p50 / p99 / max):

| Part                      | Dalian Plant              | FuShe Pass                | Karkand                   |
| ------------------------- | ------------------------- | ------------------------- | ------------------------- |
| GPU `ground select`       | 0.01 / 0.01 / 0.01 / 0.03 | 0.01 / 0.01 / 0.01 / 0.03 | 0.01 / 0.01 / 0.01 / 0.03 |
| GPU `ground draw`         | 0.72 / 0.97 / 1.10 / 1.23 | 0.68 / 0.86 / 0.90 / 0.97 | 0.50 / 0.63 / 0.76 / 0.82 |
| GPU `scene` (with it)     | 0.88 / 1.34 / 1.68 / 2.23 | 0.81 / 1.10 / 1.20 / 1.56 | 0.69 / 0.96 / 1.30 / 2.05 |
| CPU `ground select`       | 0.00 / 0.01 / 0.05        | 0.00 / 0.01 / 0.04        | 0.00 / 0.01 / 0.03        |
| CPU `ground draw`         | 0.00 / 0.01 / 0.05        | 0.00 / 0.01 / 0.03        | 0.00 / 0.01 / 0.22        |

M3.13's terrain walk took 0.01 ms p50 on the CPU; the ground's CPU side is under that. On the GPU
the median frame is about twice M3.13's (0.45 to 0.88 ms on Dalian Plant), and the ground's draw is
most of the scene pass: 0.5 to 0.7 ms at the median, for 27 to 140 thousand triangles. M3's terrain
was not timed on its own; M4.5's comparison in one build found the ground 0.28 ms dearer at the
median than the retail patches, which culled part of the ring. Past the fade the surface already
skips its layers, so the remaining cost is in the terms every pixel shades (macro colour, variation,
baked light, normals). Not optimised here: M6 sets the frame budget, and the ground's cost is
recorded for it.

The frames over 16.7 ms are single frames in the world half's CPU side, the one-off frames M3.13
recorded, longer now: Dalian Plant 21.2 ms in `descend` (the object drawer, 16.8, the first sight
of soldiers) and FuShe Pass 26.6 ms in `pass` (the scene's culling pass, 25.0, in the frame after
the GPU scene's record buffers grew, which fits M3.13's unconfirmed explanation). Their length
varies between runs: an earlier run of the same build had 18.4 and 15.9 ms. The terrain's parts
peak at 0.22 ms. They stay for M6's frame budget, as M3.13 left them.

**The menu over the scene** draws on all three maps and in the reload run, before and after the
reload (the `menu-over-scene` captures).

**The D3D9 flavour** (`out/build/rend-d3d9-check`) builds and links after this task's changes.

Changes: the three fly-over scripts; `gfx::FrameTimer` spans and `CommandList::beginTiming` /
`endTiming` (`Gfx/Timing.{h,cpp}`, `Gfx/Device.h`, `Gfx/Frame.cpp`), with the `ground draw` span
(`Ground/Ground.cpp`); `ground::releaseTree` and its call in `Import/Terrain.cpp`; README (Fly-over,
timing, Ground).

Not checked: zoom above 1 and the low terrain quality in a fly-over (M4.5 and M4.6 ran them
separately); a vehicle driven over the terrain; maps with more than 16 players; the MSVC gates and
Windows builds.
