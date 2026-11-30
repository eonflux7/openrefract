# M5.4 Foliage surface

Status: see the [index](../m5-world.md). After M5.1.

## Scope

A foliage surface in the material system (README, Material system), for trees, scattered
vegetation and any other thin, cut-out plant content.

- Inputs: base colour, normal, roughness, cutout, a transmission colour and strength (thin-surface
  translucency, lit from behind by the sun), optional occlusion. The lit colour goes through the
  air hook (M5.2). Two-sided: the back face shades
  with its normal flipped.
- Cutout coverage stays the same over distance: texture mips of cut-out content are made so that
  each mip covers as much as the top level at the material's threshold. This is a general texture
  step for cut-out materials, done where the textures load.
- Wind: a vertex-shader module that bends the surface by a per-vertex weight (stiffness) and a
  per-instance phase under a global wind (direction, strength, gusts) the frame constants carry. The
  retail import fills the weights from what M5.1 found: for trees from the vertex's height alone
  (retail sways by (R + y)²), for the undergrowth from `Undergrowth.dat`'s per-vertex sway (0 at the
  root) times its sway scales; the default wind is the native settings', not retail's.
- The optional occlusion is per vertex as well as per texel: the import fills it from the trees'
  baked leaf occlusion (the vertex's w in retail, M5.1).
- A start-up check like the other surfaces (`Material/Check`): a known input gives a known lit
  result, front and back.
- The previous transform and the wind's previous frame both feed the motion vector's inputs, so M6's
  temporal passes see moving leaves.

## Done when

The check passes, a test mesh with the surface draws in the material spheres' scene
(`BF2_REND_VK_SPHERES`) front and back lit, cut out, and moving with the wind, validation-clean.
