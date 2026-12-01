# M6.6 Sun shadows

Status: see the [index](../m6-retail-finish.md). After M6.5.

## Scope

Cascaded shadow maps for the sun (decision 2).

- Cascades fitted to the view out to the reach (about 150 to 200 m, set here per shadow quality with
  their count and size), stable as the camera moves (texel-snapped), filtered softly; every caster
  (statics, trees, the terrain, moving objects, first-person meshes into the overlay) drawn into
  them through M6.5's views.
- Beyond the last cascade the lightmaps' baked sun as the far mask, the cosine divided out (M6.1);
  the terrain's import fixed so it no longer applies the cosine twice; the statics' lightmaps checked
  for the same.
- The surfaces, the particles and the water take the shadow from one shadow function in place of
  the shadow input they read now; the bundled meshes' sun factor and the lightmaps' sun near the
  camera replaced by the cascades.
- The overgrowth's `collectShadowGeometry` and the light manager's `renderShadowMaps` skip retired.

## Done when

Shadows on the four maps from the ground and the air with no visible seam at the cascades' end or
at the far mask, Dalian Plant's low sun (22 degrees) included; their cost at 1080p in the notes; validation-clean.

## Notes
