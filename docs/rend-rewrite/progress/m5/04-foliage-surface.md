# M5.4 Foliage surface

Status: see the [index](../m5-world.md). After M5.1.

## Scope

A foliage surface in the material system (README, Material system), for trees, scattered
vegetation and any other thin, cut-out plant content.

- Inputs: base colour, normal, roughness, cutout, a transmission colour and strength (thin-surface
  translucency), optional occlusion. The lit colour goes through the air hook (M5.2). Two-sided:
  the back face shades with its normal flipped. Transmission is diffuse (decision 13): the sun and
  the sky's far side as a Lambert term on the flipped normal, times the transmission colour and
  strength, taken from what is reflected. The block keeps a slot, unused, for a forward-scattering
  lobe M6 may turn on.
- Cutout coverage stays the same over distance: texture mips of cut-out content are made so that
  each mip covers as much as the top level at the material's threshold. This is a general texture
  step for cut-out materials, done where the textures load, on the GPU: each mip's alpha scale is
  found against the top level's coverage and its BC3 alpha blocks re-encoded. Images often arrive
  after the materials that name them, so a queue matches a texture to its threshold; the first
  threshold wins, and a second, different one is logged.
- Wind (decision 13): applied in the shared vertex pull (`meshVertex`), so the scene, the cut-out
  prepass and later the shadow views and motion vectors sway alike. An optional per-vertex wind
  weight in the mesh geometry, absent by default like the joints; two layers, the whole plant
  bending about its base with its length kept and a small fast flutter, under a global direction
  and strength and a gust field moving with the wind, computed in the shader; each instance's phase
  a hash of its id. The retail import fills the weights from what M5.1 found: for trees from the
  vertex's height alone (retail sways by (R + y)²), for the undergrowth from `Undergrowth.dat`'s
  per-vertex sway (0 at the root) times its sway scales. The wind is native settings only, with an
  environment override for tuning; retail's `WindManager` is not read.
- The optional occlusion is per vertex as well as per texel: the import fills it from the trees'
  baked leaf occlusion (the vertex's w in retail, M5.1).
- A start-up check like the other surfaces (`Material/Check`): a known input gives a known lit
  result, front and back.
- The previous transform and the wind's previous frame both feed the motion vector's inputs, so M6's
  temporal passes see moving leaves.

## Done when

The check passes, a test mesh with the surface draws in the material spheres' scene
(`BF2_REND_VK_SPHERES`) front and back lit, cut out, and moving with the wind, validation-clean.
