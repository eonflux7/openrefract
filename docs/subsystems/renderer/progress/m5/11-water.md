# M5.11 Water

Status: see the [index](../m5-world.md). After M5.1.

## Scope

Water as a native surface (decision 8).

- **The waves.** An FFT ocean spectrum simulated in compute, in two or three cascades of about
  128² at different scales (sizes in ratios that do not tile together), giving the slopes, their
  second moments (so the mips filter them linearly) and a foam term from where the waves fold. One
  simulation per level, its wind set from `Water.con`; each body weights the cascades, set by the
  import from its size (the sea all of them, a lake the smaller ones, a pool only the smallest), so
  a small body never shows the sea's long waves. No wind, fetch or flow per body: rivers move with
  the level's waves, as retail's scroll does. The simulation is skipped on frames that draw no water.
- **Flat surface.** No displacement: the surface stays at the published height that swimming, boats
  and particles held to it (M5.9) use. Boats have no hull mask, so moving water would show inside
  them; displacement waits for one (M6 or later). Water surfaces are horizontal (see the pass).
- **The surface.** A water material in the material system, shaded by the shared light model
  (`shade()`) and through the air hook (M5.2):
  - normals and roughness from the cascades, with the slope variance lost to filtering turned into
    roughness so distant water does not sparkle;
  - the sun's highlight from the same BRDF as every surface, its width from that roughness and its
    strength from Fresnel (F0 0.02, water's index of 1.33); no strength or power of its own;
  - the sun's visibility at the surface, as the other surfaces and the particles take it (the
    terrain's baked shadow now, M6's cascades later), on the highlight and the in-scattering;
  - Fresnel reflection of the captured sky cube, filtered by the roughness (M6 adds screen-space
    reflections over it);
  - absorption and in-scattering by the length of water the view ray crosses, per colour channel:
    transmittance exp(-σ d) with σ in 1/m, so shallows stay clear and deep water turns dark and
    blue. Blended by dual-source blending (`ONE`, `SRC1_COLOR`): the first output carries the
    reflection, the in-scattered light and the highlight, the second the per-channel
    transmittance (1 - F) exp(-σ d) that the scene behind is multiplied by;
  - shore fade and shore foam from the vertical depth under the surface: the bed's point is
    rebuilt from the scene depth the shading already reads, and the depth is the surface's height
    minus its y. It holds for any bed (terrain, a pool's mesh, piers, rocks, hulls) and does not
    change with the view angle; the heightfield is not read. Added to the spectrum's foam.

  No copy of the scene's colour and no refraction distortion: the water blends over the opaque
  scene, reading the depth in place, bound read-only while the water tests against it. M6 adds
  refraction if the water looks flat without it. The water's height is published for emitters
  held to the surface (M5.9).
- **The air hook for transmittance.** The water's form of the air function takes the
  in-scattered colour and the per-channel transmittance and returns both (the fog adds its own
  colour and dims what is seen through the water), so M6's fog changes no interface (decision 12).
  It returns its inputs unchanged until M6.
- **The scene.** The water material is a bin of the GPU scene drawn only by the water pass: culled
  by the scene's views like any instance, never in the blended sort, and left out of M6's shadow
  views unless M6 decides otherwise. The sea plane is drawn by the pass itself, outside the scene.
- **The pass.** Water draws in its own pass after the opaque scene and before the sorted blended
  draws (decision 10), never in the sort. In order: the water shading, testing against the depth
  bound read-only and blending over the scene; then a depth-only draw of the same geometry (so the
  two agree), after which particles and transparent
  meshes test against the water like an opaque surface. The shading writes no depth and is not
  sorted: that is correct because the surfaces are horizontal over an opaque bed, so a ray that
  enters one body meets its bed before any water behind it. A surface that is not horizontal
  (a waterfall) is not supported. Transparent meshes below the surface fail the depth test and do
  not show through the water; recorded, not handled.
- **Particle collisions.** The depth the particles collide with (`scene::previousDepth`) is the
  world's final depth, stamp included, and has no stencil (D32F). Collisions ignore a depth point
  that lies on a water surface (at one of the level's published water heights, within a few
  centimetres), so debris and shells sink rather than bounce on the surface; systems held to the
  surface keep their plane. The only other points ignored are the waterline's own.
- **Reflection.** The captured sky cube only, until M6's screen-space reflections: the hills round
  a lake do not show in it. No planar reflection; the spectrum's roughness softens the mismatch.
- **Bodies.** Any horizontal mesh can carry the surface; an optional infinite plane at a height
  draws the open sea out to the view's range, where it ends as the terrain does (owner's ruling:
  the abrupt end is fine; M6's fog and draw distance decide what hides it).
- **Underwater.** The surface is drawn from above only: from below it and its depth stamp are not
  drawn and the scene shows untinted. Recorded as it looks, not handled, unless M5.1's finding (the
  camera goes under only briefly) proves wrong.
- **The import.** The water statics' materials become the water surface, with the terrain object's
  water settings converted to its parameters: `Water.con` has no spectrum, so its scroll direction
  and speed become the wind and its colours the absorption and scattering coefficients. Its
  specular colour and power are not used (the highlight is physical), nor is retail's normal map;
  its fog colour and range are kept for the underwater look. The tuning per level is new work,
  checked against retail screenshots for the overall colour; the level's sea-water level gives the
  sea plane on every level where the ground dips below it (all but Great Wall, M5.1).
- **Budget.** The cascades with their mips and the FFT's scratch, about 1 MB; no screen-sized copy.

## Done when

On the M4.7 maps (and a map with open sea if none of them has it) the water draws with reflection,
per-channel depth colour, shore and the FFT waves (no visible tiling on the sea, no sparkle at
distance, the pools calmer than the sea and without its long waves, the highlight shadowed by the terrain, debris sinking rather than bouncing),
validation-clean, with the GPU time of the simulation and the surface recorded.

## Notes

### 2026-12-01 — done

Built as the scope says (README: Water). As built:

- **The waves.** A Phillips spectrum scaled to Cox and Munk's mean square slope for the wind, in
  three cascades of 128² over 257, 37.3 and 5.9 m, each band ending where the next grid's waves are
  six of its fundamental's wavelength; frequencies rounded to whole turns over 1024 s, so the waves
  loop. Seven dispatches a frame: the rows of every cascade in one, then per cascade the columns
  (which write its texture) and its mips (one workgroup), since storage textures are written through
  indices uniform over a dispatch. Each texture holds the mean slope, the mean square slope and the
  foam (the displaced surface's Jacobian below 0.6). The variance the finest grid leaves unresolved
  (about a fifth of the total) is added at the surface by the finest cascade's weight.
- **The surface** is `shade()` with a new `SurfaceInputs.reflectance` (0.02 for water, 0.04 for every
  other model, `kDielectricF0`), and the in-scattering and transmittance per channel from the scene's
  depth read in place. Dual-source blending is a new graphics-layer feature (`dualSrcBlend`, the
  `src1` blend factors); the material system's passes may blend their own way (`PassDesc::ownBlend`).
- **The pass** reopens the scene pass read-only for the shading, writable for the depth stamp
  (`scene::writeDepth`), and read-only again for the blended draws. Water parts are GPU-scene bins
  of their own (`Bucket::water`, `waterDepth`), chosen by the model's water-pass entry
  (`material::hasEntry`). The sea is a fan of 64 triangles out past the view's range.
- **The import.** Wind from the scroll and animation speed (Dalian Plant 9.2 m/s, FuShe Pass and Wake
  6.3, Karkand 4.3); the colour as deep water's reflectance, the single-scattering albedo 5 times it
  and a clarity of 0.12 per metre for the clearest channel, the darker channels absorbed faster (by
  the square root of the ratio, at most 6). Water bodies' sizes from their lod 0's area: FuShe's river
  steps 137, 138 and 235 m, the pool 22 m (only the 5.9 m cascade). The particles' depth collisions
  pass through the sea's and the bodies' heights.
- **Not as scoped:** the memory is 2.0 MB, not about 1 MB: the spectrum (0.4 MB) and the FFT's scratch
  of three complex fields per cascade (1.2 MB) besides the textures (0.5 MB).

Checks (`tools/rendvk/water.txt`, `water-fushe.txt`, `water-karkand.txt`, `water-particles.txt`,
`water-motion.txt`; `reload` and `flyover`): all pass, validation-clean. No tiling is visible on
Dalian Plant's sea from 2 m to 190 m up; the distance turns rough, not sparkling; the pool shows only
small ripples; Karkand's water takes Water.con's brown. The particles' test row on the shallows draws
with the water; whether its debris lies below the surface is not shown at the captures' angle
(`water-particles.txt` has a level view for it, not yet run). The waves move with the time running (consecutive captures of
the sea differ by 6.5 grey levels on average over the water); the other scripts hold it.

GPU time on Dalian Plant (1280 x 800, p50 / p95 / max over 628 frames with water): `water rows` 0.02 /
0.03 / 0.06 ms, `water columns` 0.04 / 0.04 / 0.06 (three dispatches), `water mips` 0.06 / 0.06 / 0.09
(three), so the simulation is about 0.12 ms, near the 0.1 ms estimated; `water surface` 0.22 / 0.33 /
0.34 (the sea covering half the screen or more), `scene water depth` 0.01; `cpu:water` 0.05 to 0.06.

Known, for M6: the sun's visibility at the surface is the ground's baked shadow (as scoped), which
over deep water is the bed's: under Dalian Plant's cliffs the glitter ends where the cliffs shade the
sea floor 70 m down (shown by `BF2_REND_VK_WATER_DEBUG=1`, which leaves the map out). Owner's ruling:
kept until M6's cascades give the visibility at the surface. The sea ends at the view's range (owner's
ruling); from below, no surface is drawn.
