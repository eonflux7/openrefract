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
- The setting as a renderer console row; the video options map onto it in M6.11.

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
