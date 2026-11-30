# M5.3 Scene walk split

Status: see the [index](../m5-world.md). After M5.2.

## Scope

M5.2's scene walk (`Adapter/SceneWalk.cpp`) finds the scene's changes by visiting every object in
the object manager's grids each frame and comparing it with what it last handed over. Its cost
grows with every object on the map, while almost all of them never change: on Dalian Plant it walks
1,790 objects and 646 geometries a frame to find 0 to about 20 changed transforms, 0.19 ms at the
median in Release (Karkand 0.28, FuShe Pass 0.38), and the CPU's median rose by that much over
M4.7's. M5.5's trees (up to 2,515 placed objects a map, none of which move) would make it dearer
still. The walk's cost should follow what can change, not what exists.

- **Measure first.** On the three M4.7 maps: how many walked objects are in the object manager's
  update lists (`m_updateObjects`, objects whose simulation runs each tick; `m_frameUpdateObjects`,
  those with a per-frame update), and how the walk's time splits between them and the rest. If the
  dynamic set is not much smaller than the whole, the approach below is reconsidered before
  building.
- **Walk what can change.** Each frame the walk syncs the objects in either update list (from their
  roots down, as now) and the objects the engine's frustum walk visited this frame (their lod and
  fade, which the engine just touched). Everything else, registered once, is skipped.
- **Persistent hidden state.** Today an instance no sync showed this frame is hidden, which is how
  the walk notices an object leaving the grid or going under a hidden parent. With objects skipped
  that would hide them, so each instance keeps the verdict of its object's last sync, and only a
  sync changes it. How an object that leaves the grid without being destroyed (a picked-up kit) is
  noticed is found in the engine and recorded.
- **A safety net for the rest.** A static object can still change from outside: a game mode's
  `setPosition`, a visibility flag set by something else, the cull constants changed from the
  console. The skipped objects are re-checked round robin, a fixed share each frame (about 1/32), so
  such a change shows within a bounded delay instead of never. The share is set from the
  measurement.
- **A check mode** (`BF2_REND_VK_WALK_CHECK=1`): after the split walk, the full M5.2 walk runs and
  logs every object whose hand-over would have differed, with its class and what differed.
- The engine's frustum walk stays as it is: the engine animates, pushes transforms and updates
  decals through it.

## Done when

The check mode reports no misses beyond the safety net's delay on `firefight` (bots, vehicles,
kits), the three fly-overs and `scene-views`; the fly-overs' captures match M5.2's baselines; the
walk's Release time and the CPU's median are recorded against M5.2's, with the walk's time
following the dynamic set rather than the object count; validation-clean.

## Notes

### 2026-11-30 — why

Raised by the owner after M5.2's frame times: the GPU-resident scene was meant to take CPU work
away, and the CPU's median rose instead. GPU-residency removed every per-instance cost (culling,
levels, bins, the transparent sort); what rose is change detection, which this engine leaves to the
renderer because objects write their matrices in place and tell nobody. Dirty marks in the engine's
object code were rejected in M5.2 (hooks outside the renderer, and matrices changed in place would
still be missed); the engine's own update lists give the dynamic set without touching it.
