# M6.8 Fog and the draw range

Status: see the [index](../m6-retail-finish.md). After M6.1.

## Scope

Height fog and the draw range (decision 4, M5 decision 12, settled before this task: README
decisions, 2026-12-01, Fog).

- **The model** (native, `air()` and `airWater()` in `frame.slang`): an exponential height fog with
  a density at a reference height, a start distance, a height falloff and a colour. The optical depth
  is integrated analytically along the ray from the start distance to the surface. The fog colour is
  in the sky's units (to linear, times the environment's intensity and the exposure), plus a small
  forward lobe of the sun's colour (one strength and one sharpness for every level) where the fog is
  thick. Blended and additive draws take it through their premultiplied alpha, as the hook defines.
- **The fit** (retail layer): each level's density and start distance match its 50 % and 90 % depths
  (M6.1's table, retail's `calcFog`) on a horizontal ray at the reference height, the median height
  of the level's ground. Where that needs a start before the camera (Songhua Stalemate, Highway
  Tampa), the start is 0 and the 90 % depth is matched. The scale height is 300 m for every level,
  tuned here. The fit's numbers per level go in the notes.
- **The range's end:** the transmittance is scaled to 0 over the last 15 % of the range, so every
  view ends in full fog colour on the sphere at the view distance. The projection's far plane moves
  to twice the range; the far plane the engine reads is unchanged.
- **The sky** takes the height fog at the range's distance in each direction, forced to full fog
  colour at the horizon and easing off over the first few degrees above it; in the environment's
  capture likewise.
- **Under water:** the water fog fitted the same way (no height falloff) and its colour, blended in
  over the first 10 m below the surface as retail's `postProductionUpdateFog` does; the sky's
  underwater mode unchanged.
- **The water surface** (`airWater`): the fog over the water's own light and the dimming of what is
  seen through it, without fogging the scene behind twice.
- M5.12's crossfade checked under the haze.
- A CPU check that logs each level's fitted transmittance at retail's 50 % and 90 % depths.

## Done when

The fog matches retail's 50 % and 90 % depths at the reference height on the four maps, and the 90 %
depth on Songhua Stalemate and Highway Tampa (the strongest hazes); nothing pops at the range's end
on the ground, from a hilltop or from an aircraft; the sky meets the range's end without a line;
validation-clean.

## Notes
