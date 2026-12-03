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

## Notes

### 2026-11-30 — done

Built as decision 13 says (README: Material system, Lighting and its Wind, Textures, GPU scene):

- **Transmission in the lighting.** `SurfaceInputs.transmission` (0 for every other model) lights
  the back face: the sun times the shadow and the environment's diffuse light times the occlusion,
  both about the reversed normal, as a Lambert term. The light check gained five thin cases (two
  in the furnace, three under the sun: front lit, lit from behind, half shadowed from behind).
- **The foliage surface** (`Material/Foliage.{h,cpp}`, `foliage.slang`, `foliagescene.slang`,
  `foliageblended.slang`): the reflected colour is base times (1 - strength), the transmission
  colour times base times strength, so a leaf never returns more than its base colour. Two-sided
  and cut out by default. The material check gained four foliage cases.
- **Wind** (`Wind/`, `wind.slang`) in `meshVertex`, from the new optional `foliage` attribute
  (bend, flutter, occlusion), so the scene, the cut-out prepass and the blended pipeline sway alike;
  the mesh record grew from 256 to 272 bytes and the frame constants from 256 to 352 (this frame's
  wind and the last frame's). The occlusion rides beside the texture coordinates in the scene
  entries' varyings: a lone float varying the depth entry does not read was dropped from its
  interface and warned (four validation warnings in the first run).
- **Coverage-preserving mips** (`Texture/Coverage.{h,cpp}`, `coverage.slang`). The first check used
  a texture of random opaque texels; its box mips hold only a few distinct alphas, so ties at the
  boundary bin overshot by 0.04 to 0.06 on mips of 256 and 64 texels. Two changes: the boundary
  takes the next bin up where that comes closer, and the check uses soft blobs (a value noise),
  which is what leaf cards look like; mips of 256 texels or more now come within 0.03 (up to 0.32
  of coverage lost without the step). `Device::describe` was added for it.
- **Test plants** in the spheres' scene (`Scene/Spheres.cpp`) and `tools/rendvk/foliage.txt`.

Result: `foliage` passes (Dalian Plant, 40 s, validation 0 errors and 0 warnings); the checks log
as expected and the plants draw cut out at the sides of the spheres from four headings, the lean
changing between the two wind captures half a second apart. The three fly-overs, which draw no foliage
yet, still match their baselines (max 0.2 on Dalian Plant, 0.1 on FuShe Pass and Karkand), each
validation-clean: the changes to the vertex pull, the mesh record, the lighting and the frame
constants leave existing content as it was.

Left for later tasks:

- The standard surface does not ask for coverage-preserving mips; M5.5's import decides for the
  trees' leaf materials whether they become foliage (they do, by its scope) and whether other
  cut-out content (fences, nets) should opt in, which would change the fly-overs' baselines.
- The wind moves vertices out of their variant's box by up to about twice the bend weight; M5.5 and
  M5.6 pad the bounds or the cull radius by the largest weight.
- Normals are not bent with the wind; the lighting of a leaning plant is that of an upright one.
- Captures that include swaying content repeat only with `BF2_REND_VK_WIND_TIME` set; M5.5's
  baselines need it.
- The forward-scattering lobe has its place in the block and is not read (M6).
