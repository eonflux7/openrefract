# M6.8 Fog and the draw range

Status: see the [index](../m6-retail-finish.md). After M6.1.

## Scope

Height fog and the draw range (decision 4, M5 decision 12).

- The air function becomes an exponential height fog (density, height falloff, colour, with the sun's
  in-scattering towards the sun); the retail layer fits each level's to retail's 50 % and 90 % depths
  (M6.1's table) and its fog colour; the underwater fog from the water fog over the first 10 m.
- The sky takes the fog towards the horizon.
- Each view's range ends on a sphere at the level's view distance, the projection's far plane moved
  out so it never cuts inside the range; the far plane the engine reads unchanged.
- M5.12's crossfade checked under the haze.

## Done when

The fog matches retail's depths on the four maps and on Songhua Stalemate and Highway Tampa (the
strongest hazes), nothing pops at the range's end, validation-clean.

## Notes
