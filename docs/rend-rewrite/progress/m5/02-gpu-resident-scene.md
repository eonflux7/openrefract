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
  counts as well, and sorting only the keys the frame produced), and drawn in that order; M5.9 adds the particles to the same keys. The overlay
  layer keeps its own order after the world.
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
- Culling stays one thread per instance: M5.1 counts under 5,000 persistent instances a level.

## Done when

The M4.7 maps draw as before (the fly-over and walk screenshots against M4.7's baselines), with no
per-frame touch of statics, no CPU bin sizing and no CPU transparent sort; the test producer's
instances draw, cull and change level like registered ones; an object moved while out of view (a
vehicle driven behind the camera) is current the frame it comes back, and a zoomed view draws
further; validation-clean with synchronization
validation; the CPU and GPU frame times and the scene's counts recorded against M4.7's.
