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
