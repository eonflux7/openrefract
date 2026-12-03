# M5.14 Close

Status: see the [index](../m5-world.md). After every other M5 task.

## Scope

On Dalian Plant, FuShe Pass and Strike at Karkand (and a map with open sea if none of them has
one), with bots and vehicles:

- the scripted fly-overs and ground-level walks, extended through trees, grass, roads and water, and
  a firefight for decals and particles; validation-clean with synchronization validation;
- Release frame times against M4.7's, with each M5 system's GPU and CPU parts listed (the scene's
  CPU cost per frame among them, which no longer grows with the static instances), and its GPU
  memory against M5.1's budgets;
- a map reload, leaving no M5 resources behind;
- the menu over the scene;
- the D3D9 flavour still builds.

## Done when

All of the above pass and the milestone summary is written.

## Notes

### 2026-12-01 — done

Runs: single player (`--singleplayer-map`, 16 players with bots), 1280x800, RTX 2060, warm effect
cache, through `tools/rendvk/run.py`, on the code of M5.13. Every run ended with exit 0, without a
`[FRONTIER]`, a stop or a skip line for an M5 system.

**Coverage.** The three fly-overs already pass through the M5 systems: Dalian Plant's sea and its
plant from the sea, the trees along the edges and the slope walk, grass at eye height, and the road
walks on all three maps (M4.7's walks follow the compiled roads); FuShe Pass's rivers and pool and
Karkand's sea are in `water-fushe` and `water-karkand`. `firefight` (bots and their vehicles on
Dalian Plant, 16 players) drives the decals and particles. The task-level scripts (`trees`, `grass`,
`roads`, `decals`, `effects`, `water`, `impostors`, `spawn`, `soldiers`) passed on the same code
(M5.13's run, `20261201-135440-m513`). No fly-over was extended: their paths already cross every
system, and their baselines stay M4.7's until M6 changes the look (their differences are the M5
content, M5.13).

**Synchronization validation** (RelWithDebInfo, `BF2_REND_VK_VALIDATION=sync`, logged as "validation
on, with synchronization"; run `20261201-141936-m514-sync`):

| Run                   | Presents | Validation |
| --------------------- | -------- | ---------- |
| Dalian Plant fly-over | 11,261   | 0 / 0      |
| FuShe Pass fly-over   | 8,057    | 0 / 0      |
| Karkand fly-over      | 8,136    | 0 / 0      |
| `reload` (Dalian)     | 5,993    | 0 / 0      |
| `firefight` (Dalian)  | 28,230   | 0 / 0      |

**The map reload.** At each unload the GPU scene drops every instance (752 trees among them), the
scatter's layers and its stream (26,290 rows), the particles (0 emitters, instances and ring slots
left), the heightfield's regions and the ground's tree; the trees' adapter logs its instances
removed. The meshes stay with their templates, as since M3.6 (370 at both unloads, so no growth), and
the impostors with them. The overlay's levels and the water's simulation belong to the view and are
kept (M5.7, M5.11). The menu draws over the scene on all three maps and before and after the reload
(the `menu-over-scene` captures).

**The D3D9 flavour** (`out/build/rend-d3d9-check`) compiles and links `bf2_client` (M5.13).

**Frame times**, Release (`out/build/rend-vk-release`, validation off), each fly-over and the
firefight without captures and with `exec game.lockFps 0`, from `spawn-screen` on (`frametimes.py
--skip loading,loaded,menu,quit`; run `20261201-143116-m514-timing`). Times in ms, p50 / p95 / p99 /
max; the M4.7 rows are its "with walks" rows, the same paths:

| Map, path         | Frames | Interval                    | CPU                         | GPU                       |
| ----------------- | ------ | --------------------------- | --------------------------- | ------------------------- |
| M4.7 Dalian       | 8,351  | 1.13 / 1.74 / 2.18 / 21.20  | 0.42 / 0.86 / 1.24 / 16.59  | 0.99 / 1.56 / 1.82 / 2.38 |
| Dalian            | 8,353  | 2.32 / 3.13 / 3.69 / 7.52   | 1.00 / 1.59 / 2.12 / 6.97   | 2.24 / 2.95 / 3.20 / 4.30 |
| M4.7 FuShe        | 5,145  | 1.12 / 1.60 / 1.81 / 26.60  | 0.50 / 0.88 / 1.19 / 25.66  | 0.91 / 1.46 / 1.56 / 2.31 |
| FuShe             | 5,147  | 2.56 / 3.25 / 3.89 / 6.32   | 1.10 / 1.81 / 2.67 / 4.54   | 2.47 / 2.92 / 3.13 / 3.58 |
| M4.7 Karkand      | 5,436  | 0.97 / 1.55 / 1.97 / 12.90  | 0.41 / 0.69 / 0.97 / 11.84  | 0.79 / 1.09 / 1.62 / 2.68 |
| Karkand           | 5,234  | 2.09 / 2.63 / 3.32 / 4.30   | 0.92 / 1.46 / 1.75 / 3.44   | 1.98 / 2.40 / 3.06 / 3.92 |
| Firefight, Dalian | 46,629 | 3.58 / 4.16 / 10.11 / 28.56 | 1.51 / 3.07 / 10.07 / 28.43 | 3.48 / 3.64 / 3.78 / 4.87 |

The M5 systems' parts (GPU p50 / p99 / max on the fly-overs, Dalian / FuShe / Karkand, and the
firefight; CPU likewise). A row naming several passes or parts adds their percentiles, so its max
is an upper bound:

| Part                                    | Dalian             | FuShe              | Karkand            | Firefight          |
| --------------------------------------- | ------------------ | ------------------ | ------------------ | ------------------ |
| GPU `scene` (the ground's draw in it)   | 1.55 / 2.60 / 3.17 | 1.72 / 2.48 / 2.88 | 1.27 / 2.20 / 2.93 | 2.63 / 2.93 / 3.86 |
| GPU `ground draw` (overlay and decals)  | 1.23 / 1.94 / 2.05 | 1.21 / 1.63 / 1.77 | 0.80 / 1.34 / 1.43 | 1.91 / 1.98 / 2.52 |
| GPU `cull` + `cull stream`              | 0.03 / 0.04 / 0.09 | 0.03 / 0.05 / 0.08 | 0.03 / 0.05 / 0.09 | 0.04 / 0.05 / 0.12 |
| GPU sort (count, scan, scatter, emit)   | 0.06 / 0.13 / 0.21 | 0.12 / 0.15 / 0.18 | 0.13 / 0.18 / 0.23 | 0.13 / 0.17 / 0.23 |
| GPU `scatter` (grass)                   | 0.10 / 0.14 / 0.18 | 0.11 / 0.14 / 0.16 | 0.14 / 0.20 / 0.22 | 0.11 / 0.14 / 0.21 |
| GPU `overlay` (roads, frames it runs)   | 0.01 / 0.05 / 0.16 | 0.01 / 0.05 / 0.10 | 0.00 / 0.03 / 0.04 | 0.01 / 0.04 / 0.10 |
| GPU water simulation (rows to mips)     | 0.08 / 0.13 / 0.23 | 0.08 / 0.13 / 0.20 | 0.08 / 0.12 / 0.18 | 0.08 / 0.13 / 0.23 |
| GPU `water surface`                     | 0.01 / 0.17 / 0.26 | 0.01 / 0.04 / 0.07 | 0.00 / 0.03 / 0.06 | 0.05 / 0.07 / 0.21 |
| GPU `scene blended`                     | 0.02 / 0.17 / 0.28 | 0.03 / 0.06 / 0.09 | 0.02 / 0.06 / 0.09 | 0.08 / 0.17 / 0.51 |
| GPU particles (update, emit, keys, rows)| none live          | 0.02 / 0.02 / 0.05 | 0.02 / 0.02 / 0.05 | 0.05 / 0.05 / 0.15 |
| GPU decals (`decal cull`, `froxel bin`) | none live          | none live          | none live          | 0.01 / 0.02 / 0.05 |
| CPU `scene walk`                        | 0.21 / 0.65 / 2.30 | 0.31 / 1.39 / 2.37 | 0.22 / 0.79 / 1.94 | 0.33 / 0.74 / 3.33 |
| CPU `gpu scene cull`                    | 0.05 / 0.12 / 0.34 | 0.04 / 0.10 / 0.19 | 0.04 / 0.07 / 0.24 | 0.15 / 0.29 / 1.66 |
| CPU particles, water, decals, overlay   | 0.05 / 0.13 / 1.83 | 0.05 / 0.15 / 0.64 | 0.03 / 0.11 / 0.27 | 0.06 / 0.15 / 3.63 |
| CPU `world` (the renderer's whole frame)| 0.47 / 1.10 / 3.45 | 0.56 / 1.77 / 4.43 | 0.47 / 1.07 / 2.42 | 0.80 / 1.60 / 5.74 |

The GPU's median frame is about 2.2 to 2.7 times M4.7's. The ground's draw grew from 0.72 / 0.68 /
0.50 ms to 1.23 / 1.21 / 0.80 (it reads the road overlay and the decals and gained M5's lighting
terms: horizon and specular occlusion), and the scene's other draws from about 0.16 to 0.32 ms on
Dalian Plant; the new passes outside the scene pass add about 0.3 ms (scatter, water simulation,
sort, cull). The firefight is the heaviest at 3.5 ms (the ground's draw at 1.9 ms with the decals on
it), well inside a 16.7 ms frame and with every part bounded; neither is optimised here, since M6
sets the frame budget. The renderer's CPU frame (`world`) is 0.47 to 0.80 ms at the median; the scene
walk stays 0.2 to 0.3 ms with 1,372 to 3,531 instances, since the static instances are no longer
walked (M5.3). The frames over 16.7 ms (two, both in the firefight's fight, 28.6 and 19.5 ms) are CPU
frames outside the renderer: its `world` took 2.4 and 2.8 ms in them. M4.7's one-off frames of 21
and 27 ms in the fly-overs did not recur in these runs (7.5 ms at most).

**GPU memory** against M5.1's budgets (decision 15 raised the overlay's to 64 MB; M5.11 dropped the
water's copies), from the load lines and the tasks' notes, on Dalian / FuShe / Karkand:

| System                 | Held                                                          | Target |
| ---------------------- | ------------------------------------------------------------- | ------ |
| Scene (M5.2)           | stream rows 15 MB (65,536 of 240 B), instance data 0.5 MB, bins and sort | 32 MB  |
| Trees (M5.5)           | instances in the scene (752 / 2,392 / 747)                    | 1 MB   |
| Impostors (M5.12)      | 19.5 / 31.5 / 31.5 MB                                         | 32 MB  |
| Scatter (M5.6)         | density maps 2 / 5 / 0.8 MB (its rows are the scene's stream) | 8 MB   |
| Ground overlay (M5.7)  | 64 / 56 / 40 MB                                               | 64 MB  |
| Decals (M5.8)          | 0.9 MB                                                        | 4 MB   |
| Particles (M5.9)       | 7.3 MB (pool 4, curves 2, emitters 0.5, instances 0.75) and the sort keys | 16 MB  |
| Water (M5.11)          | 2.0 MB                                                        | 48 MB  |

About 110 MB itemised on Dalian Plant and 118 MB on FuShe Pass, within every target; the impostors
are the closest to theirs (M5.12). No per-system total is logged by the graphics layer; the scene's
bins and the sort's buffers are not itemised.

Not checked: a vehicle driven by the script (the firefight's vehicles are the bots'); zoom above 1 in a
fly-over; maps beyond the three; more than 16 players; the MSVC gates and Windows builds.
