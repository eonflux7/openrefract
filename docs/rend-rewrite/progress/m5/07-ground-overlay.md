# M5.7 Ground overlay and roads

Status: see the [index](../m5-world.md). After M5.1.

## Scope

Roads, and anything else painted onto the ground, through an overlay the ground shades (decision 5).

- **The overlay.** Clipmap levels centred on the camera, each holding colour, normal, roughness and
  coverage at twice the previous level's texel size (decision 15): 1024² levels from 2 cm, as many
  as reach past the view's range (8 for retail's ranges, out to about 1.3 km). Levels scroll
  toroidally: when the camera moves, only the uncovered rows and columns are redrawn, under a
  budget per frame. Built for several views as the ground is (M4 decision 7). The outer levels
  cover what a whole-terrain level would (M5.1: roads span the whole map; M6's draw distance goes
  beyond the finest levels).
- **Writers.** Overlay geometry is drawn from above into the levels with blending, in an order the
  writer gives (a road over another). Writers are general meshes with an overlay material (colour,
  normal and roughness maps and a coverage mask, with a texture mapping of their own); the overlay
  knows no roads.
- **The ground.** The terrain surface blends the overlay into its inputs before lighting, from the
  finest level that covers the point, faded between levels. No depth bias, no geometry over the
  ground.
- **Roads.** The retail import turns compiled roads into overlay writers: their meshes and their
  materials. The compiled-road queue the engine adapter's walk fills is no longer emptied unread.
- Memory against M5.1's budget.

## Done when

On the M4.7 maps every compiled road draws on the ground at every distance, with no gap, float or
flicker in the M4.7 road walks and fly-overs, validation-clean, with the overlay's update cost and
memory recorded, and a reload leaving none of its resources behind.

## Notes

### 2026-11-30 — decisions before building

The owner chose uniform clipmap levels from 2 cm over the coarse whole-terrain level (decision 15):
a 0.5 m level is 128 MB on a 2048 m map, past the overlay's 48 MB, and finer than pixels beyond
about 330 m need; 2 cm keeps roads near the feet half as soft as M5.1's 4 cm for 8 MB more.

### 2026-11-30 — done

Built as the scope and decision 15 say (README: Ground overlay, Roads):

- **The overlay** (`Overlay/`, `Shaders/overlay.slang`, `overlaywrite.slang`): 1024² levels from
  2 cm, as many as reach past the view's range: 8 on Dalian Plant (1,208 m, 64 MB), 7 on FuShe Pass
  (604 m, 56 MB), 5 on Strike at Karkand (151 m, 40 MB), within decision 15's 64 MB target. Windows scroll toroidally in steps of 16 texels;
  at most two levels' worth of texels are drawn a frame, finest first.
- **Writers** are meshes of the geometry pool with standard surfaces; the overlay knows no roads.
- **The ground** (`psGround`) blends the level matching the footprint, crossfaded between levels and
  towards each window's edge, into its base colour, roughness and normal before lighting.
- **Roads** (`Adapter/Roads.cpp`): compiled roads are overlay meshes placed in retail's order; their
  queue is no longer emptied unread for drawing (`RoadCompiled::draw` stops). The bodies both
  flavours build moved unchanged into `Geom/RoadCompiledShared.inc`; the D3D9 flavour still compiles
  (`rend-d3d9-check`). Flat static road templates (at most 10 cm tall) are writers too: on all
  three maps every road template is flat, the concrete slabs and the intersections, so the
  "taller stays a mesh" branch is not reached by vanilla content checked so far.
- Retail's second road texture and its distance fade are not drawn (README: Roads).

**Checks.** `tools/rendvk/roads.txt` (new, Dalian Plant's reactor roads) passes: standing, from 30,
120 and 450 m, a 700 m jump, zoomed, and `renderer.drawRoads` off and on (the difference is the road
texture over the colormap's track). With it `reload` (17 roads live after the second load),
`flyover`, `fushe-flyover`, `karkand-flyover`, `trees` and `scene-views` pass, validation 0 errors and
0 warnings each. Dalian's and Karkand's fly-overs match their baselines (max 5.6 and 1.9); FuShe's
`road-end` (8.1) and `long-shallow` (6.3) differ by the roads, now drawn with their markings, and by
the trees, both newer than that baseline.

**Cost** (`--timing`, ms, p50 / p99 / max): the overlay passes 0.05 / 0.07 / 0.17 on Dalian's
fly-over, 0.06 / 0.07 / 0.17 on FuShe's, 0.03 / 0.04 / 0.05 on Karkand's; the CPU update 0.18 / 0.25
/ 0.42, 0.19 / 0.27 / 0.78 and 0.11 / 0.13 / 0.18. The levels are the view's and are kept across a
reload as the ground's are; the roads' meshes and writers are removed at unload.
