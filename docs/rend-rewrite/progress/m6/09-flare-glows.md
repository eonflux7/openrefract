# M6.9 The flare and the glows

Status: see the [index](../m6-retail-finish.md). After M6.8.

## Scope

The sun flare and the glows, with their visibility found on the GPU.

- A visibility pass: for each flare or glow, the share of samples around its centre that the depth
  buffer does not hide, written to a buffer the draws read; no readback, no occlusion query.
- The sun flare (`flaresprite`, `Skydome.flareDirection`) drawn additively with that visibility, not
  under water.
- The glows (the bundled meshes' `alpha_one` parts) as an additive surface of the material system,
  faded by their visibility and the fog.
- The SkyDome flare skips and the additive queue's skip retired.

## Done when

The flare fades behind buildings and terrain, Dalian Plant's and Midnight Sun's glows draw and hide
behind walls, validation-clean.

## Notes
