# M5.11 Water

Status: see the [index](../m5-world.md). After M5.1.

## Scope

Water as a native surface (decision 8).

- **The waves.** An FFT ocean spectrum simulated in compute, in two or three cascades of about
  128² at different scales, giving the displacement, the normals, the roughness and a foam term from
  where the waves fold. Each body sets its wind speed, direction and fetch (the sea choppy, a lake or
  a pool calm); bodies with the same settings share one simulation.
- **Small displacement.** Cosmetic only, capped at a few decimetres (start at 0.3 m), faded to zero
  where the water is shallow over the heightfield (so it never pokes through the shore) and with
  distance. The game keeps the flat plane: swimming, boats and particles held to the surface (M5.9)
  use the published height, not the waves. The sea draws as a camera-centred grid, dense near the
  camera; the flat water statics are re-gridded by the import so they can move too.
- **The surface.** A water material in the material system, through the air hook (M5.2): normals
  and roughness from the cascades, with the detail lost to filtering turned into roughness so distant
  water does not sparkle; a sun highlight whose width follows that roughness; Fresnel reflection of
  the captured sky cube (M6 adds screen-space reflections over it); refraction of the opaque scene
  with absorption and in-scattering by the depth of water seen through it (shallows light, deep water
  dark); shore fade and shore foam from the water's depth over the heightfield, added to the
  spectrum's foam. It needs a copy of the opaque scene's colour, made once a
  frame before the transparent draws, only when water is visible, at half resolution unless that
  shows; the depth is read in place, bound read-only while the water tests against it. The water's
  height is published for emitters held to the surface (M5.9).
- **The pass.** Water draws in its own pass after the opaque scene and before the sorted blended
  draws (decision 10), never in the sort. In order: the colour copy (only when water is visible);
  the water shading, testing against the depth bound read-only and writing colour without blending,
  since it composites its refraction itself; then a depth-only draw of the same displaced geometry
  (the same grid and displacement, so the two agree), after which particles and transparent meshes
  test against the water like an opaque surface. Transparent meshes below the surface are missing
  from the refraction; recorded, not handled.
- **Reflection.** The captured sky cube only, until M6's screen-space reflections: the hills round
  a lake do not show in it. No planar reflection; the spectrum's roughness softens the mismatch.
- **Bodies.** Any mesh can carry the surface; an optional infinite plane at a height draws the open
  sea out to the view's far plane.
- **The import.** The water statics' materials become the water surface, with the terrain object's
  water settings converted to its parameters: `Water.con` has no spectrum, so its scroll direction
  and speed become the wind, its colours the absorption and scattering colours, its specular the
  highlight's strength; retail's normal map is not used. The tuning per level is new work, checked
  against retail screenshots for the overall colour; the
  level's sea-water level gives the sea plane where M5.1 finds the content wants one.
- Underwater (the camera below the surface) is recorded as it looks, not handled, unless M5.1 finds
  the game goes there often.

## Done when

On the M4.7 maps (and a map with open sea if none of them has it) the water draws with reflection,
refraction, shore and the FFT waves (no visible tiling on the sea, no sparkle at distance, the
displacement never through the shore or the boats), validation-clean, with the GPU time of the
simulation and the surface recorded.
