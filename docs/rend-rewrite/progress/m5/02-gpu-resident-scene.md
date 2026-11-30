# M5.2 GPU-resident scene

Status: see the [index](../m5-world.md). After M5.1.

## Scope

The GPU scene (README, GPU scene) made GPU-resident (decision 10), before M5 brings the trees
(up to 2,515 a level, M5.1), the scatter and the particles into it. Today the CPU touches every live instance
each frame (`gpuscene::touch`), sums each bin's capacity from the live list, and sorts and records the
transparent draws one by one; only the CPU writes instances.

- **Changes only.** An instance is live from `addInstance` until it is hidden or removed; `touch`
  and the per-frame live list go. Every placed object is registered at load, not at its first touch.
  Per-instance parameters join the record: a cull size and a fade band (decision 11; the GPU
  computes the fade the retail side now hands over as the opacity), and flags for what only the
  owner knows (hidden, casts shadow, layer). Statics that never change cost the CPU nothing per
  frame.
- **Changes come from the objects, not the camera** (decision 11). The engine's walk visits only
  the objects in the camera's frustum grid, so it cannot be the source: an object moving out of
  view would keep a stale transform, joints and level, which M6's shadow views would draw, and a
  child the walk skipped under a culled parent is out of view, not hidden. The adapter hands over
  each object's changes whether it is in view or not: either marked dirty where the engine sets an
  object's transform, lod or flags, or found by a walk of every object without the frustum that
  compares with the last hand-over (under 5,000 a level), whichever measures cheaper and misses
  nothing. The hidden flag comes from the engine's flags (`OFIsVisible`, `OFIsDisabled`, the render
  switches) and their inheritance down the object tree only. Whether the engine updates an
  animated mesh's joints while it is out of view is recorded for M6's shadows.
- **Cull size, not draw distance** (decision 11). An instance is culled when its projected size
  falls below its cull size, with the view's zoom and far plane per view, so a zoomed scope sees
  further and a shadow view uses its own. The adapter converts retail's threshold (M5.1: the
  template's cull-radius scale and the constant 4, or 5 for soldiers and player-controlled objects
  and their children) into the cull size; content that states a distance (the overgrowth's view
  distance) is converted per instance from its radius. The fade is stateless, a dithered band
  around the threshold; retail's rate limit is dropped.
- **The GPU decides what draws.** `cull.slang` tests each instance's world box against the view and
  its cull size, computes the fade, chooses the level and, inside a level's crossfade range, the
  two levels with their dither weights, and writes the draws and records into the bins with
  atomics. Each bin's space is an upper bound kept with the scene's changes: the parts its
  instances could draw there, changed only when an instance is added, removed or changes variant,
  or a material changes; a producer of the transient stream declares its bound when it reserves its
  range. The CPU does no per-frame work for the bins but one indirect draw each, and no draw can be
  dropped, so the dropped-draw count goes. (Not a prefix sum: an indirect draw's argument offset is
  recorded by the CPU, so a layout only the GPU knows cannot be drawn without reading it back;
  2026-11-30 below.)
- **A transient instance stream.** A range of the instance table that compute writes each frame,
  with the same record and the same culling, levels, bins and shading. A producer reserves its
  range when it is set up and writes the instances and their count on the GPU; motion vectors read
  the previous transform the producer writes (for regenerated content, the same transform the frame
  before). Checked with a test producer under a `BF2_REND_VK_*` flag; M5.7 and M5.10 use it.
- **One sort for blended draws.** Blended parts and the instances below full opacity are culled
  and keyed by depth on the GPU, sorted in one GPU sort (one radix sort, sized for M5.1's particle
  counts as well, and sorting only the keys the frame produced), and drawn in that order by one
  pipeline with one indirect draw: premultiplied blending (decision 7) needs one blend state, and
  each material model that can be blended registers a blended shading function that the pipeline
  picks per draw. M5.10 adds the particles to the same keys. The fade is a dither, so a fading
  instance is not blended. The overlay layer keeps its own order after the world.
- **Views.** Culling and compaction take a list of views (the camera now; M6's shadow cascades
  later), each with its own bins and sort. Each view carries a range beyond which nothing draws,
  set from retail's far plane for now; M6 derives it from its fog, without changing the scene's
  interface (decision 12).
- **The air hook** (decision 12). One shader function every native forward surface calls on its lit
  colour, with the view's constants: opaque as colour in, colour out; blended in premultiplied
  form (colour scaled by transmittance, inscatter added times alpha), so additive and blended draws
  take fog correctly once it exists. It returns its input unchanged until M6. M5.2 adds it and
  calls it from the existing surfaces (standard, terrain); M5's new surfaces call it from the
  start.
- **A cut-out prepass** for the opaque bins whose material cuts out: depth only with the alpha test,
  then the shading pass tests depth equal without discarding. M5.1 measured 7 to 17 fragments per
  covered pixel in grass and 3 to 7 through tree crowns without one.
- **Where the changes come from** (decided 2026-11-30 below). The retail layer compares every
  registered geometry each frame with what it last handed over; the engine's frustum walk keeps
  running for what the engine needs from it (visual updates, the decals' drawn flag, the draw
  stamps), and only the objects it did not visit get the transform push, without the decal call.
- Culling stays one thread per instance: M5.1 counts under 5,000 persistent instances a level.

## Done when

The M4.7 maps draw as before (the fly-over and walk screenshots against M4.7's baselines), with no
per-frame touch of statics, no CPU bin sizing and no CPU transparent sort; the test producer's
instances draw, cull and change level like registered ones; an object moved while out of view (a
vehicle driven behind the camera) is current the frame it comes back, and a zoomed view draws
further; validation-clean with synchronization
validation; the CPU and GPU frame times and the scene's counts recorded against M4.7's.

## Notes

### 2026-11-30 — design before building

Two parts of the scope as planned could not work: an indirect draw takes its argument offset and its
pipeline from the CPU when it is recorded, so neither a bin layout from a GPU prefix sum nor one
depth order across several pipelines can be drawn without reading them back. Owner's decision:

- Bins: space sized by an upper bound kept with the scene's changes (instances, variants,
  materials; producers declare theirs), filled by the GPU with atomics. Rejected: a prefix sum with a
  fixed stride per bin (tens of MB lost to the bin that dominates), and device-generated commands
  (not guaranteed on mid-budget drivers).
- Blended draws: one pipeline over the one sorted stream, the material model picked per draw.
  Rejected: sorting within each pipeline (wrong order across materials) and a CPU sort beside a GPU
  one (meshes and particles would not interleave).
- The changes come from a comparison walk over every registered geometry in the retail layer. Dirty
  marks would need hooks in the engine's object code, outside the renderer, and would still miss
  matrices the engine changes in place: a geometry holds pointers into its object's matrices.

### 2026-11-30 — built and checked

Built in five steps, each run against the M4.7 baselines: the changes from the objects (the scene
walk, `Adapter/SceneWalk.cpp`, with every geometry's sync), the view's range and the air hook, the
GPU sort of blended draws with the one blended pipeline, the per-view outputs, then the cut-out
prepass and the transient stream. The README's GPU scene section ("GPU-resident (M5.2)") describes
the result.

- **The walk.** A first version took every root from `getAllObjectsFromGrid`, which rebuilds a map
  of every registered object on each call: 4.85 ms a frame at the median on Dalian Plant. One
  sphere query over the whole world per grid (collision and no collision) takes the roots instead:
  0.19 to 0.38 ms in Release. The engine's frustum walk keeps running for what the engine needs
  from it.
- **Out of view.** `tools/rendvk/scene-views.txt` looks away from the fighting bots for 20 s and
  back. While away, the walk hands over every object (about 790 pushes a frame, nothing visible),
  but the scene's changed transforms stay at 0 at the median and the changed joints near 0: the
  engine does not animate soldiers it does not draw, so they keep their last drawn pose. The walk
  runs before the culling pass, so the first frame back draws them current (the `back` and
  `back-settled` captures agree). A vehicle driven behind the camera was not scripted; a rigid
  object's transform is pushed whether it is seen or not. For M6's shadows: out-of-view soldiers
  cast their last drawn pose.
- **Zoom.** The same view from the sea, 520 m from the plant, at 60 and 6 degrees: the zoomed view
  draws 22 instances (42 draws); with `BF2_REND_VK_CULL_IGNORE_ZOOM=1` (a `[TEMP]` switch, retired
  at M5.14) it draws 9 (30 draws), and the wide view is the same either way (80 against 77).
- **The prepass.** Three bins cut out on Dalian Plant and Karkand; with the prepass on, the
  fly-overs' captures still match M4.7's (max 0.2).
- **The stream.** `BF2_REND_VK_TEST_STREAM=256` with its grid ahead of the ground view: 256 turning
  copies of a dock piece (`dock_straight_10m` variant 2, the most placed mesh with levels) draw lit
  and depth-correct, are culled against the view and by size (visible 173 against 88 in
  `ground-still`, fading up to 109 against 33), and the count stepping every 30 frames shows no
  stale rows. The test producer chose a variant with levels, but the grid stood too close for many
  coarser levels to show (level draws hardly moved); the stream's instances take the culling
  pass's level choice like any other row, which the registered instances exercise.
- **Validation.** Every run 0 errors and 0 warnings; `scene-views` and the stream fly-over also with
  synchronization validation (`BF2_REND_VK_VALIDATION=sync`, new).

Frame times, Release, each fly-over without captures and with `exec game.lockFps 0` as M4.7 measured
them, "M3.13 path" (ms, p50 / p95 / p99 / max):

| Map, path           | Interval                   | CPU                        | GPU                       |
| ------------------- | -------------------------- | -------------------------- | ------------------------- |
| M4.7 Dalian         | 1.01 / 1.68 / 2.19 / 21.20 | 0.39 / 0.81 / 1.14 / 16.59 | 0.88 / 1.53 / 1.83 / 2.38 |
| M5.2 Dalian         | 1.08 / 1.69 / 2.14 / 5.37  | 0.54 / 0.99 / 1.56 / 4.29  | 0.96 / 1.52 / 1.97 / 2.59 |
| M4.7 FuShe          | 1.14 / 1.61 / 1.80 / 26.60 | 0.52 / 0.87 / 1.17 / 25.66 | 0.92 / 1.49 / 1.58 / 2.31 |
| M5.2 FuShe          | 1.08 / 1.40 / 1.55 / 3.31  | 0.85 / 1.18 / 1.46 / 3.22  | 1.01 / 1.30 / 1.37 / 1.54 |
| M4.7 Karkand        | 0.98 / 1.60 / 2.17 / 3.25  | 0.44 / 0.74 / 1.00 / 2.90  | 0.81 / 1.26 / 1.91 / 2.68 |
| M5.2 Karkand        | 1.07 / 1.66 / 2.19 / 4.16  | 0.70 / 1.29 / 1.77 / 3.12  | 0.95 / 1.42 / 1.83 / 2.52 |

The CPU's median rises by 0.15 to 0.33 ms: the walk over every object each frame, which replaces
the touches of the walked ones (the world half's `scene walk` 0.19 / 0.38 / 0.28 ms p50). The
one-off frames of 17 to 26 ms are gone; with walks, Karkand keeps one of 14.2 ms, the culling pass's
CPU side (11.1 ms) in one frame, a bin layout or table growth at first sight. The GPU adds about 0.1
ms at the median: the sort (four passes, 0.05 ms together) and the prepass. The culling pass itself
is 0.02 ms on the GPU.
