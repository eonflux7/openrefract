# M6.4 Motion vectors and anti-aliasing

Status: see the [index](../m6-retail-finish.md). After M6.2.

## Scope

Three anti-aliasing settings: off, SMAA and temporal (decision 1).

- **Motion vectors.** A velocity target written by every opaque pass: the GPU scene from each
  instance's and joint's previous transform and the wind's last frame (the scatter's instances
  included), the ground and terrain from the camera, the first-person overlay from its own previous
  view; the camera's previous view-projection in the frame constants.
- **Temporal.** A sub-pixel jitter on the scene's and the overlay's projections (not on shadow views),
  a history in linear HDR before the tonemap, reprojected by the motion vectors and clamped to the
  current neighbourhood; a mask for the blended draws and the water, which have no motion vectors; a
  texture mip bias while it is on; a reset on a camera cut and a resize.
- **SMAA.** The reference's edge detection, blend weights and neighbourhood blending on the
  tonemapped image, its area and search textures vendored with their licence.
- The setting as a renderer console row; the video options map onto it in M6.12.

## Done when

Each setting works on the four maps' fly-overs and in the firefight, with captures of edges,
foliage and the dithered fades, and the cost of each at 1080p in the notes; validation-clean.

## Notes

### 2026-12-01 — done

**What was built** (README, Motion vectors and anti-aliasing). Every scene pass binds the colour,
an RG16F motion target and an R8 mask. The water's shading binds the colour alone: its
dual-source blend writes one target. Every opaque surface writes its motion: meshes from the
instance's and joints' previous transforms and the last frame's wind; impostors per pixel; the
ground, the water and the grid from the camera; the sky from its last matrix; the first-person
overlay from its own last view. The cut-out prepass and the impostors' bake use a `vsDepth` entry
without the motion. The blended draws keep their coverage in the mask at its largest, and the water's
depth pass writes 0.5. `renderer.antiAliasing` (off by default; `BF2_REND_VK_ANTI_ALIASING` for runs)
picks the setting:

- **Temporal:** Halton (2, 3) jitter over 8 frames; one resolve pass in YCoCg on Karis-compressed
  colours into an RGBA16F history that the tonemap reads; a 3x3 Gaussian onto the unjittered pixel
  centre, the longest motion of the neighbourhood, a five-tap Catmull-Rom history and a clip to the
  variance box. The blend is 0.1, rising to 0.7 under the mask. The dither pattern moves each frame,
  and surface samplers take a -0.5 mip bias. The history is dropped after a 50 m jump, a 0.25 s
  gap, a resize or a frame without the scene.
- **SMAA:** the reference (vendored, MIT, commit `71c806a`), high preset, luma edges, after the
  tonemap.

The graphics layer gained `independentBlend`, `TextureDesc::srgbView` (a target's sRGB view, for
SMAA's input) and `SamplerDesc::detailBias` with `Device::setDetailBias`. The material passes name
each target's use (`material::TargetUse`).

**Captures** (`tools/rendvk/antialiasing.txt`, run `20261201-171730-m64-fourth`, validation 0/0):
the plant's edges, a crane, the birch stand, the long shallow view's fades, a sideways walk and a
turn captured while moving, and a 600 m cut, each with all three settings. SMAA smooths the
geometric edges (the crane's diagonals, the fence) and leaves the foliage's cut-out noise and the
dithered fades as they are. Temporal resolves all of them. The lattice stays clean while the
camera walks, with no smear behind the edges. The fades become blends. The first frame after the
cut shows nothing of the view before it. The first SMAA run found that targets had no sRGB view:
SMAA's targets were refused, and SMAA logged that and was skipped (hence `srgbView`).

**Cost at 1080p**, Release, RTX 2060, `game.lockFps 0`, no captures, from `spawn-screen` on
(runs `20261201-171951-m64-timing-off`, `-smaa`, `-temporal`). GPU frame time in ms, p50 / p95, with
M6.2's p50 before the change:

| Map, path | M6.2 | Off | SMAA | Temporal |
| --------- | ---- | --- | ---- | -------- |
| Dalian Plant fly-over | 3.63 | 3.84 / 5.03 | 4.28 / 5.54 | 4.19 / 5.46 |
| FuShe Pass fly-over | 4.09 | 4.28 / 5.01 | 4.71 / 5.58 | 4.62 / 5.22 |
| Strike at Karkand fly-over | 3.09 | 3.33 / 3.98 | 3.88 / 4.64 | 3.77 / 4.46 |
| Dragon Valley fly-over | 3.46 | 3.90 / 4.76 | 4.28 / 5.17 | 4.35 / 5.05 |
| Firefight, Dalian Plant | 5.44 | 5.66 / 6.35 | 6.06 / 6.70 | 6.12 / 6.78 |

- **The motion and mask targets** cost 0.2 to 0.25 ms at the median, 0.44 ms on Dragon Valley,
  whose trees write motion from the wind in both frames. Every setting pays this, off included.
- **SMAA's passes** take 0.36 ms at the median: edges 0.08 to 0.09, weights 0.15 to 0.21, blend
  0.09 to 0.10. The frame grows by 0.38 to 0.55 ms.
- **The temporal resolve** takes 0.29 to 0.30 ms. The frame grows by 0.35 to 0.46 ms; the scene
  pass is up to 0.14 ms slower with the mip bias.

The firefight's interval reaches 7.3 to 8.2 ms at the 95th percentile, inside decision 6's 10 ms. Its
99th percentile (10.5 to 10.6 ms) is the CPU frames M6.2 noted.

### 2026-12-01 — tuning, SMAA T2x and the sharpening

Owner's review after the task: temporal was blurry, and SMAA might do better. The decision of the
same day added SMAA T2x as a fourth setting (decision 1, amended) and the sharpening; README,
Motion vectors and anti-aliasing, has what was built.

**Why temporal was soft.** Not a defect: the jitter's sign, the motion and the viewport check out.
Three things in the design soften it. The 3x3 Gaussian that filters the current frame
(exp(-2.29 d²), σ ≈ 0.47 px) settles a held image at about that blur. Nothing sharpens afterwards.
Each frame while moving reads the history between its pixels, which softens it more.

**Measure.** The fine detail of each capture against off's: the mean |Laplacian| of luma over two
classes of off's pixels, picked from a 9x9 box of off's own |Laplacian| (so the choice does not
follow off's noise): texture (the 30th to 85th percentile) and edges (the top 3 %). Aliasing counts
as detail too, so every setting lands below 1 on edges; texture near 1 means no blur. The script is
not kept: it is the four lines above over `tools/rendvk/antialiasing.txt`'s captures.

Texture detail against off, M6.4 as built, then each change (held views: edges, crane, foliage,
fades; then the walk and the turn, captured while moving):

| Temporal | Held views | Walk | Turn |
| -------- | ---------- | ---- | ---- |
| M6.4 (run `20261201-171730-m64-fourth`) | 0.53 to 0.64 | 0.42 | 0.36 |
| Blend 0.1 to 0.2 by where the history is read, unsharpened | 0.55 to 0.65 | | |
| ... and sharpened 0.5 | 0.73 to 0.82 | 0.60 | 0.51 |
| ... sharpened 1.0 | 1.20 to 1.49 (overshoots: rings) | | |
| Filter exp(-3 d²), sharpened 0.5 (kept; run `20261201-191337-aa-water-fixed`) | 0.80 to 0.88 | 0.68 | 0.55 |

SMAA keeps 0.95 to 1.0 of the texture; SMAA T2x 1.0 to 1.23 (its two frames' SMAA strengthens some
fine contrasts). At falloff 3.0 the crane's lattice and the foliage stay resolved (crops compared
by eye), and edge detail moves from 0.36-0.46 to 0.40-0.54 of off, still far below SMAA's 0.69-0.74.
The mip bias (-0.5) was not tuned.

**T2x's sub-pixel pairing.** SMAA.hlsl's table gives the camera jitter for each subsample index
with y up, without saying whether it is the image's offset or the sample's place. Both pairings ran
side by side (runs `20261201-185331-aa-tune-exp1`, `-185612-aa-tune-exp2-f3`). Reading it as the
image's offset gave the lower edge energy (smoother edges) in all four held views in both runs, and
the smaller RMS difference over the edges from the converged temporal image in all four views of
the first run (two of four in the second, against a different reference). That reading is kept
(`kT2xPhases`).

**The water and the blended draws' outputs (M6.4's bug).** The owner saw the water streaked with
horizontal lines and a copied part of the scene under T2x, and the water split in half under
temporal. A view of the motion target showed (0.5, 0) on every water pixel with the camera held: the
water's mask. The water's depth pass declared `SV_Target1` and `SV_Target2` without a first
target, and Slang numbered them from 0 (the SPIR-V had locations 0 and 1). The mask landed in the
motion, and the motion in the colour, whose writes are off. Every water pixel was reprojected from
half the image away. Temporal dropped what fell outside the image and clipped the rest, hence the
half; T2x's resolve (the reference's, without a test for leaving the image) read the clamped edge
column along each row, hence the streaks. The blended draws had the same shape (`SV_Target0` and
`SV_Target2`): their coverage went to location 1, the motion target, whose writes are off for them,
so the mask never had the blended draws in it. Both structs now give their locations
(`[[vk::location]]`), checked in the SPIR-V (water depth 1 and 2, blended 0 and 2); the other
shaders' targets run from 0 without a gap. The AA script gained the sea: a held view low over it,
and a sideways move and a turn over it captured while moving, in all four settings. After the fix
the sea matches off and SMAA in all of them.

**Captures** (`tools/rendvk/antialiasing.txt`, run `20261201-191337-aa-water-fixed`, validation
0/0): each held view in all four settings and temporal unsharpened, the walk and the turn in all
four, the sea held, walked and turned in all four, and the cut for temporal and T2x.

**Cost at 1080p**, Release, RTX 2060, `game.lockFps 0`, no captures, Dalian Plant fly-over only
(owner's call), from `spawn-screen` on. GPU frame time in ms, p50 / p95, and the passes' p50:

| Setting | Frame | Passes |
| ------- | ----- | ------ |
| Off (M6.4) | 3.84 / 5.03 | tonemap 0.06 |
| SMAA (M6.4: high) | 4.28 / 5.54 | edges 0.08, weights 0.15, blend 0.09 |
| SMAA, ultra and predicated | 4.20 / 5.51 | edges 0.10, weights 0.16, blend 0.09 |
| SMAA T2x | 4.57 / 5.71 | edges 0.10, weights 0.16, blend 0.10, resolve 0.09, sharpen 0.07 |
| Temporal (M6.4) | 4.19 / 5.46 | resolve 0.29 |
| Temporal, sharpened | 4.37 / 5.51 | resolve 0.29, sharpen 0.07 |

Runs `20261201-185856-aa-tune-timing-smaa`, `-190650-aa-tune-timing-smaa-t2x`,
`-190747-aa-tune-timing-temporal`. The ultra preset and the depth's predication add about 0.01 ms
each to the edges and the weights. T2x costs about 0.35 ms over SMAA: its resolve, the sharpening
and the sharpening's extra target. The timing ran before the water fix, which changes
which target two outputs land in and nothing of the passes' work. The SMAA timing session's firefight run failed to spawn in 30 s
(the script's `spawn-failed`; validation 0/0, no crash), and the firefight was not timed again.
