# M5.2 GPU-resident scene

Status: see the [index](../m5-world.md). After M5.1.

## Scope

The GPU scene (README, GPU scene) made GPU-resident (decision 10), before M5 brings tens of
thousands of trees, the scatter and the particles into it. Today the CPU touches every live instance
each frame (`gpuscene::touch`), sums each bin's capacity from the live list, and sorts and records the
transparent draws one by one; only the CPU writes instances.

- **Changes only.** An instance is live from `addInstance` until it is hidden or removed; `touch`
  and the per-frame live list go. Per-instance parameters join the record: a draw distance and a
  fade range (the GPU computes the fade the retail side now hands over as the opacity), and flags
  for what only the owner knows (hidden, casts shadow, layer). The engine adapter turns what the
  engine's walk decides each frame into these changes, as M5.1 finds it must; statics that never
  change cost the CPU nothing per frame.
- **The GPU decides what draws.** `cull.slang` tests each instance's world box against the view and
  its draw distance, computes the fade, chooses the level and, inside a level's crossfade range, the
  two levels with their dither weights. Draws are compacted on the GPU: a pass counts each bin's
  draws, a prefix sum lays the bins out, and a pass writes the draws and records; the CPU sizes no
  bin, and the dropped-draw count goes.
- **A transient instance stream.** A range of the instance table that compute writes each frame,
  with the same record and the same culling, levels, bins and shading. A producer reserves its
  range when it is set up and writes the instances and their count on the GPU; motion vectors read
  the previous transform the producer writes (for regenerated content, the same transform the frame
  before). Checked with a test producer under a `BF2_REND_VK_*` flag; M5.6 and M5.9 use it.
- **One sort for blended draws.** Transparent parts and the instances below full opacity are culled
  and keyed by depth on the GPU, sorted in one GPU sort (one radix sort, sized for M5.1's particle
  counts as well), and drawn in that order; M5.9 adds the particles to the same keys. The overlay
  layer keeps its own order after the world.
- **Views.** Culling and compaction take a list of views (the camera now; M6's shadow cascades
  later), each with its own bins and sort.
- **A cut-out prepass** for the opaque bins whose material cuts out, if M5.1's overdraw numbers ask
  for one; otherwise recorded as not needed and why.
- Culling stays one thread per instance unless M5.1's tree counts ask for a coarser pass first.

## Done when

The M4.7 maps draw as before (the fly-over and walk screenshots against M4.7's baselines), with no
per-frame touch of statics, no CPU bin sizing and no CPU transparent sort; the test producer's
instances draw, cull and change level like registered ones; validation-clean with synchronization
validation; the CPU and GPU frame times and the scene's counts recorded against M4.7's.
