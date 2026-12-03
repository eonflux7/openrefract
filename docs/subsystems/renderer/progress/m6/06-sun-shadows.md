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
- **Per shadow quality** (wired to the video options in M6.12): off (no cascades, the far mask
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

### 2026-12-01 — done

**What landed** (README, Sun shadows): `Shadow/Shadow.{h,cpp}` fits the cascades (practical splits
from 1 m, bounding spheres snapped to whole texels in a basis across the sun) and hands them to the
depth views as the layers of one D32F array; `Shadow/Blocks.h` is their block in the frame
constants; `Shaders/shadow.slang` the one shadow function, reached through `frame.slang`'s
`sunVisibility` (and `sunVisibilityAt` for the particles' corners). Every receiver takes it: the
meshes (`meshShade`), the ground, the water, the particles and the first-person overlay, whose frame
constants carry the scene's cascades. The graphics layer gained a depth attachment's layer, a
pipeline depth bias (`depthBiasClamp` required) and comparison samplers, read through a second
sampler binding (7) of the bindless table, since Slang refuses two sampler types on one binding.
The terrain's import divides the lightmaps' cosine out while it stitches them (`compose::Cosine`,
against the primary heightmap's normals); the statics' lightmaps needed no fix: retail's static
shader (`StaticMesh_dx9.dfx`, `getDiffusePixelLighting`) multiplies green by its own N·L, so their
green is the visibility alone. `LightManager::renderShadowMaps` is no longer logged as a skip; the
overgrowth's `collectShadowGeometry` keeps its stop, unreachable since nothing calls it.

**Choices made here.**
- Casters up-sun of a cascade are kept by pulling its near plane back by the camera's range (at most
  1.5 km), not by depth clamping: D32F over that depth keeps a fraction of a millimetre, so the device
  needs no extra feature (README decision amended).
- The local soldier's body casts nothing: in first person the engine never calls the third-person
  skinned mesh's draw, so no instance of it reaches the scene; looking down in the sun shows the
  crane's lattice over the ground and the sleeve, and no soldier.
- The search reaches occluders 20 m away (a widest penumbra of about 19 cm); the filter keeps
  between 1.5 and 12 texels; the edge band is 6 % of a layer, the far band 15 m.
- The cascades are picked with constant indices (`held`): the first form indexed the cascade array
  with a run-time index, which put it in scratch memory and made the ground pass cost 7 ms even with
  shadows off. Two other attempts gave nothing and were dropped: leaving the cascade array attached
  between its passes, and sampling the cascades before the ground's surface.

**Checks.** `tools/rendvk/shadows.txt` (Dalian Plant's plant, vehicles, grass, tree stand, the far
take-over and two views from the air), `shadows-cascades.txt` (the same tinted by cascade, with the
first cascade's depth inset) and `shadows-spawned.txt` (first person under a roof and in the sun);
the depth-view scripts now run with `BF2_REND_VK_SHADOWS=off`, since their test view appears only
when no owner sets views. Runs `20261201-212731-shadows+shadows-cascades+depth-views` (final code),
`20261201-210651-maps+shadows-spawned+dalian` (first person, the four maps' held views, Dalian's
regression run), RelWithDebInfo with validation: validation 0/0 in every run. Long soft shadows from
the crane, pylons and trees, no acne, no visible seam at the splits or at the far take-over; the
ground lit through the stitched map is brighter now that the cosine is not applied twice. From the
air at 170 m and more the whole ground is past the reach and reads the baked visibility, as decided.
Swimming is ruled out by construction (whole-texel centres, radii fixed by the field of view) but was
not watched in motion: every script holds its views. The spawn's clicks missed once more in a later
Dalian run (the known HUD-pointer issue, M6.5).

**Cost at 1080p**, Release, RTX 2060, `--timing shadows` per quality (runs
`20261201-2129*-final-{off,low,medium,high}`), GPU ms per frame at the median and p95 of the held
views:

| Quality | Cascades (sum of p50) | Ground draw p50 / p95 | Scene p50 / p95 | Plant view p50 / p95 | Stand view p50 / p95 | Air view p50 / p95 |
| ------- | --------------------- | --------------------- | --------------- | -------------------- | -------------------- | ------------------ |
| off     | —                     | 3.65 / 4.33           | 4.92 / 6.84     | 6.30 / 7.73          | 5.71 / 6.03          | 6.03 / 6.30        |
| low     | 0.56                  | 3.71 / 4.90           | 5.33 / 7.86     | 8.03 / 10.12         | 7.85 / 8.10          | 6.49 / 7.18        |
| medium  | 0.98                  | 3.58 / 5.13           | 5.38 / 8.20     | 8.82 / 10.88         | 8.64 / 8.86          | 6.30 / 7.56        |
| high    | 1.26                  | 3.70 / 5.25           | 5.57 / 8.41     | 10.37 / 11.43        | 9.18 / 9.42          | 6.59 / 8.12        |

Culling the four views costs 0.1 ms, their ground selection 0.03 ms. The rest of the difference is
the shading. Left for M6.11: high exceeds the 10 ms p95 at the plant; the shadow code costs the
ground about 0.7 ms even with shadows off (with the call removed the ground drew in 2.84 ms; the
registers it reserves, not its taps), which pipelines without it for the off setting would recover;
the far cascade (0.6 to 1.1 ms) could take a larger `sizeScale` or be redrawn less often.

### Follow-up, 2026-12-02: the filter reviewed

A review of the filter (sun and local lights) found, in order of weight:

1. Every tap compared against the depth at the centre. The bias covers about 3 texels (the
   normal offset and the raster slope bias), while the search reaches up to 12. On a slope the
   search found the receiver itself as an occluder: penumbrae came out too sharp, and the "nothing
   found, lit" exit never fired. Wide filters darkened their side nearest the sun. Now every tap
   compares against the receiver's plane at its own place (`shadowfilter.slang`'s `receiverSlope`,
   from the geometric normal, followed up to a slope of 4). The search's margin adds the plane's rise
   over a texel.
2. 16 point taps covered about 6 % of the search disc, so thin casters (fences, poles, cut-out
   foliage) could be missed whole and then lit. The search now gathers 2 × 2 texels a tap (4× the
   texels for the same fetches). When every texel is an occluder the point is shadowed without
   filtering.
3. The Poisson set filled a square, not the disc: its farthest tap was at 1.23 radii, its RMS
   radius 0.92 (a uniform disc's is 0.71). The local lights took its first 12, whose centre is off by
   a quarter radius. Both now use Vogel discs (`kShadowDisc8/12/16`), centred and inside the unit
   disc.
4. A blocker found beyond the search distance gave a radius wider than the search, so a pixel next
   to one whose search found nothing jumped from lit to wide. The radius is now kept within the
   search's.
5. The local lights averaged the occluders' reverse-Z depths before converting them; they now
   average distances.
6. One turn of the taps is computed per point. The handover band between cascades reads one cascade
   per pixel under temporal anti-aliasing (`ShadowFrame::counts.y`, set when the resolve averages 8
   or more frames, so not under SMAA T2x), instead of both. One filter call site keeps the filter
   compiled once.

Tried and dropped: `[unroll]` on the tap loops. It cost 0.4 to 0.9 ms of GPU time in every view (the
plant's p95 rose from 12.49 to 13.44 ms), the air view included, where almost no pixel runs the
filter: registers, not taps. The loops stay `[loop]`.

**Checks** (RelWithDebInfo with validation, `out/build/rend-vk`, 1080p, AA off unless noted):
`shadows` and `lights` against baselines recorded from the previous code (run
`20261202-153256-pcss-before`): `shadows` 13 captures, none over 6 (max 3.8). The differences are
one-texel shifts along shadow edges and foliage moving in the wind. In `lights`, the lamp and fade
views are under 6. The shot and throw views differ by about 20 only because the soldier spawned
facing the other way down the alley. `shadows` under temporal anti-aliasing
(`20261202-153957-pcss-taa`) shows no band at the handover. Validation 0/0 in every run. The test
views have no wide penumbra on a steep slope, so item 1's case was not shown directly.

**Pipelines** (`BF2_REND_VK_PIPELINE_STATS=1`, runs `pcss-stats-old`, `pcss-stats-tables`), fragment
stage: the ground 245 → 252 registers and 192 → 0 bytes of local memory; the lit foliage and
impostors 227–248 → 252–255; the unlit foliage 211 → 168; the other unlit pipelines unchanged
(166–168). The lit code is 15–20 % larger.

**Cost**, `--timing shadows`, GPU ms p50 / p95. Two runs of the same build differ by up to 1 ms at the
plant, so no change shows beyond that:

| Build                                | Plant         | Vehicle       | Stand         | Far           | Air          |
| ------------------------------------ | ------------- | ------------- | ------------- | ------------- | ------------ |
| before (`pcss-before-timing`)        | 10.41 / 12.49 | 11.23 / 11.76 | 10.44 / 10.94 | 9.86 / 10.21  | 8.19 / 9.03  |
| `[unroll]` (`pcss-after-timing`)     | 10.87 / 13.44 | 11.77 / 12.57 | 10.72 / 11.54 | 10.18 / 10.69 | 8.93 / 9.27  |
| final, run 1 (`pcss-tables-timing`)  | 12.62 / 13.51 | 12.33 / 12.95 | 10.58 / 11.18 | 10.37 / 10.48 | 7.72 / 8.89  |
| final, run 2 (`pcss-tables-timing2`) | 11.30 / 13.54 | 11.78 / 13.10 | 10.47 / 11.37 | 10.05 / 10.99 | 8.49 / 9.08  |
| computed taps, run 1                 | 10.32 / 12.38 | 11.17 / 11.93 | 10.31 / 10.86 | 10.49 / 11.75 | 8.61 / 9.41  |
| computed taps, run 2                 | 10.67 / 12.63 | 11.30 / 12.10 | 10.31 / 11.07 | 10.31 / 10.49 | 8.13 / 9.33  |

The computed-taps build (the Vogel taps as a formula instead of tables) compiles to the same
registers and local memory as the final one (its binary 128 bytes smaller), so the gap between their
rows is noise too. A Release timing for M6.11 should take more than one run per build.

### Follow-up, 2026-12-02: the mountains' shadows cut off from the air

The owner saw, flying over Dalian Plant, the western mountains' shadow end at a hard line inside the
third cascade, a line that moved with the camera and further out as the view tilted up. Each cascade
reached up the sun only the camera's range (610 m there) beyond its sphere, so under the 22-degree
sun nothing more than about 225 m above the receivers was drawn into it: the mountains' upper parts
(416 m against ground at about 153 m) fell beyond the near plane. Every cascade now also reaches far
enough that the heightfield's highest point (scanned once per load) plus 60 m for what stands on it
lies inside it, rounded up to 50 m, at most 2.5 km (was 1.5 km). Dalian's log: depth ranges 886,
1038, 1302 and 2108 m, ground top 418 m. The raster bias's clamp is a share of the depth range, so it
widens to about half a metre in the middle cascades. Checked by the owner in flight at the same spot.
