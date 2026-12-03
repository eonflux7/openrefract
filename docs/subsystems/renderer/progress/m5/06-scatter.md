# M5.6 Scatter

Status: see the [index](../m5-world.md). After M5.2 and M5.4.

## Scope

A native scatter system for ground cover, and the vanilla undergrowth through it (decision 3).

- **Layers.** A scatter layer is a density texture in world space (its own origin and spacing, as
  the terrain's textures, M4 decision 3) and a list of types: a mesh, a density, a scale range, how
  far it aligns to the ground normal, a ground tint (how much of the terrain's macro colour it takes)
  and its range. Any number of layers.
- **Generation.** Each frame a compute pass walks the cells within range of the view, places
  candidates in each cell by a deterministic hash of the cell (stable as the camera moves), keeps
  those the density allows, puts them on the heightfield with its normal (M4 decision 8), thins and
  fades them with distance and writes them into its range of the scene's transient instance stream
  (M5.2), which culls them for each view, chooses their levels and draws them with the rest. Nothing
  is kept between frames; a cache is added only if measurements ask for one. The generation keeps
  to cells within range of the camera; the shadow views (M6) cull the same instances.
- **Drawing** with the foliage surface and its wind (and so the air hook), the baked shadow and occlusion from the
  terrain's world-space inputs.
- **The import.** `Undergrowth.cfg`, `.raw` and `.dat` become layers, types and pool meshes, with
  densities that give about retail's amount of grass. The import converts retail's lattice into a
  plain density in instances per m² (M5.1: floor(√d × 17.07)² / 17.07² for a type's density d) and
  the material-id map into one density layer per material; the scatter knows no lattice. The undergrowth's per-patch reads of
  `terraindata.raw` through the terrain adapter go (M4.6).
- The view's range and density scale are native quality settings.

## Done when

On the M4.7 maps that ship undergrowth it draws stable under a moving camera, faded at its range,
validation-clean, with its GPU time and instance counts recorded, and a reload leaving none of its
resources behind.

## Notes

### 2026-11-30 — decisions before building

The owner chose the scatter's shape (decision 14): one stream listing several variants, a tint per
instance filled from the ground's colour, thinning by each plant's own hashed cull distance through
the scene's fade, generation out to the range times the square root of the zoom inside the
frustum, up normals as volume normals, `Skew` baked.

### 2026-11-30 — done

Built as the scope and decision 14 say (README: Scatter, GPU scene's transient streams):

- **The scene.** A stream lists the variants its writer may write and counts, in each bin, the one
  that puts the most parts there; it keeps what it added so a mesh binned again takes exactly that
  away. Instances carry a tint (in the record's three padding words, so it stays 240 bytes), applied
  to the base colour and the transmission in `meshShade`, kept within 1. The wind's phase is a hash
  of the instance's place, since a stream's rows move between frames. A removed stream's rows go to
  the front of the free list and a new stream takes a free run long enough, so a level reload reuses
  them instead of growing the table. M5.2's test producer is gone (`[RETIRE-WHEN: m5-scatter]`).
- **The scatter** (`Scatter/`, `Shaders/scatter.slang`): cells of 4 m, one thread per cell and type,
  up to 256 candidates a cell; the stream is made again before a frame's culling only when its
  variants change or it needs more rows. The bound counts each layer's peak coverage, which the
  owner gives.
- **The adapter** (`Adapter/Undergrowth.cpp`) replaces the three retail undergrowth units; the bodies
  both flavours need moved unchanged into four `.inc` files, and the D3D9 flavour still compiles
  (`rend-d3d9-check`, the twelve undergrowth objects). Grass takes retail's detail factor (2 in gamma
  space, as the ground) times the macro colour as its tint; the bend weight is retail's sway times
  `SwayScale`, a 2 cm flutter at the top; leaves' look as the trees' (roughness 0.8, transmission
  0.35), by eye.
- **The terrain import** hands out the ground's inputs (`retail::terrainGround`).
- **What retail's undergrowth alone reached now stops:** the drawer's `+0x3C` (bounds occlusion)
  logs `[FRONTIER]` and aborts, as `+0x38` has since M5.5, and the terrain adapter's per-patch
  answers (height range, colour map, lightmap, no-detail flag) stop with a log line. `firefight`
  (bots, vehicles, 288 s) and the fly-overs reach neither.

**Checks.** `tools/rendvk/grass.txt` (new, Dalian Plant's ambient grass) passes: standing and prone
in four directions, the sway between two captures half a second apart, a 10 m step that keeps the
near grass in place, a view from 8 m above with the thinning over the last half of the 50 m range,
a zoomed view (15 degrees) where the grass reaches further, and the range halved, `undergrowth.enabled
0` and `renderer.drawUndergrowth 0` with the grass gone and back. With it `reload`, the three
fly-overs, `trees` and `scene-views` pass, validation 0 errors and 0 warnings each; every level's
layers and stream are removed at its unload. The fly-overs' captures match their baselines but
FuShe Pass's `road-end` (6.0, the threshold): the baseline is older than the trees, and the grass is
new in its foreground.

Levels (layers, types, rows reserved, density maps): Dalian Plant 2 layers, 3 types, 26,290 rows,
2 MB; FuShe Pass 5, 10, 24,494, 5 MB; Karkand 3, 6, 26,796, 0.8 MB (513²). The rows are 240 bytes,
6 MB a level; their bins about 1 MB.

**Cost.** Release, the fly-overs without captures and with `exec game.lockFps 0`, from the first
held view on, once as is and once with `renderer.drawUndergrowth 0` (ms, p50 / p95 / max):

| Map, path      | Scatter pass (GPU) | Scene pass (GPU)   | Scene pass, no grass | Plants written p50 / max |
| -------------- | ------------------ | ------------------ | -------------------- | ------------------------ |
| Dalian         | 0.10 / 0.12 / 0.18 | 0.93 / 1.49 / 2.22 | 0.90 / 1.37 / 2.03   | 803 / 6,898              |
| FuShe          | 0.11 / 0.13 / 0.16 | 1.12 / 1.54 / 1.92 | 1.08 / 1.52 / 1.92   | 1,499 / 2,823            |
| Karkand        | 0.14 / 0.20 / 0.21 | 0.79 / 1.25 / 1.93 | 0.79 / 1.03 / 2.10   | 72 / 1,233               |
| Dalian, grass  | 0.20 / 0.27 / 0.28 | 1.91 / 2.14 / 2.96 |                      | 7,229 / 10,099           |

`grass` is the capture script (captures cost their frames; its numbers are from that run). The
densest spot writes 7.2k plants within Dalian's 50 m (10k zoomed) against retail's 11k: plants
thin out over the last half of the range rather than all being placed, about 0.58 of them (a
uniform cut between half the range and the range). No frame overflowed its rows. The scatter pass
is the generation alone; its plants are drawn in the scene pass, one indirect draw each, as every
instance is.

In `grass`, `above-back` comes out framed differently from the other views of the same camera
line (seen once, in the last run); the grass itself draws in it. Not looked into.

Left for later tasks:

- One draw per plant, as for every scene instance; clusters or a visibility buffer are M6's.
- The bound is still loose on Karkand (26.8k rows for at most 1.2k plants on the fly-over): the
  peak coverage of a square, times twice the disc. Measurements on the densest spots of other maps
  (Daqing 28k at 75 m in retail) can tighten it.
