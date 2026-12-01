# M6.6 Sun shadows

Status: see the [index](../m6-retail-finish.md). After M6.5.

## Scope

Cascaded shadow maps for the sun (decision 2, settled before this task: README decisions,
2026-12-01, Sun shadows).

- **The graphics layer:** a depth attachment that writes one layer of an array, a slope-scaled depth
  bias and depth clamping in the pipeline description (the `depthClamp` feature), and a comparison
  sampler.
- **The cascades:** layers of one D32F array, drawn every frame through M6.5's views. Each is fitted
  with a bounding sphere around its slice of the view and snapped to whole texels, so it holds still
  as the camera moves and turns; the splits follow the practical scheme (about 0.75) with a short
  first cascade (about 8 m). Casters up-sun of a cascade are depth-clamped onto its near plane, and
  the view's culling and the ground's selection drop the near plane so they are drawn. Every caster:
  statics, trees, the ground, moving objects, and the local soldier's third-person body as a
  shadow-only caster where the engine keeps it (checked here; left out and noted if it does not).
- **Per shadow quality** (wired to the video options in M6.11): off (no cascades, the far mask
  everywhere, moving objects casting nothing); low 3 cascades of 1024² to 150 m; medium 4 of 1536²
  to 175 m; high 4 of 2048² to 200 m.
- **One shadow function** (native, shared): the cascade chosen by distance, a normal offset scaled
  by the cascade's texel and the angle to the light, then a penumbra from the light's size (a blocker
  search, the sun's 0.53°) filtered with comparison taps, falling back to plain PCF without the search
  where the penumbra is under a texel. Cascades blend over a band at each split, the last into the far
  mask over about 15 m. M6.7's lights reuse the penumbra and filter with their own size.
- **The far mask** beyond the reach: the lightmaps' baked sun with the cosine divided out (where the
  baked normal's cosine is not small); the terrain's import fixed so it no longer applies the cosine
  twice; the statics' lightmaps checked for the same. Instances without lightmaps (bundled meshes,
  trees) keep their per-instance sun visibility beyond the reach; near the camera the cascades
  replace it and the lightmaps' sun.
- **The receivers:** the surfaces, the ground, the water (per pixel), the particles (once per
  particle in the simulation) and the overlay's meshes (at their world position) take the shadow
  from the function in place of the inputs they read now.
- A debug view of the cascades (their split colours) next to M6.5's depth inset.
- The overgrowth's `collectShadowGeometry` and the light manager's `renderShadowMaps` skips retired.

## Done when

Shadows on the four maps from the ground and the air with no visible seam at the splits or at the
far mask and no swimming as the camera moves and turns, Dalian Plant's low sun (22 degrees)
included, its long shadows from casters outside the cascades too; the first person's weapon shaded
under cover; the cost per quality at 1080p in the notes; validation-clean.

## Notes
