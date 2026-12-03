# M3.9 GPU culling and indirect draws

Status: see the [index](../m3-native-base.md). After M3.8, whose chains it selects from.

## Scope

- A compute pass over the frame's live list tests each instance's box against the frustum, picks
  its level of detail from M3.8's chain by projected error (or the authored variant when the engine
  set one) and writes the draws per pipeline, drawn with indirect count draws.
- The distance cull and fade are the engine's, applied before the adapter's list, until M6 sets the
  draw distance with the fog (PLAN.md).
- The transparent bucket is a small CPU list sorted at update time: fading instances and blended
  materials (1 static and 61 bundled in vanilla, mostly glass and cockpits; M3.2).
- Statistics of instances, draws and triangles come back for the timing file.
- Occlusion culling is M6 (decision 6). The scene and this pass leave room for two-phase culling.

## Done when

Static meshes are culled, LOD-selected and drawn with indirect count draws, and the statistics reach
the timing file.

## Notes

### 2026-11-29 — done

The culling pass is in (README, GPU scene): `Shaders/cull.slang` runs before the scene pass opens
(`scene::begin` calls `gpuscene::cull`; the world half now runs the engine adapter's walk before it
opens the scene, so the pass sees the frame's touches). The graphics layer gained compute pipelines,
`dispatch`, `fill`, `copy` and `drawIndexedIndirect` (README, Graphics layer); the device now needs
`drawIndirectCount` and `drawIndirectFirstInstance`.

Choices made here, each within the scope:
- **Bins, not one pipeline list per frame.** A part's bin is its pipeline and its mesh's index
  buffer (the pool has several blocks, and an indirect draw has one index buffer), kept in the part
  record and checked once a frame per touched mesh. The CPU sizes each bin's run from the most parts
  any form of each live variant draws there, so a run cannot overflow; the pass counts drops anyway
  (0 throughout).
- **The box test is the variant's box placed in the world**, against the six planes of the
  view-projection; the level choice is M3.8's, moved into the pass unchanged. Transparent draws use
  the same test and choice on the CPU.
- **The draws inside a bin are unsorted** (the threads' order): with bindless materials and vertex
  pulling nothing changes between them. On Dalian Plant every frame draws with 2 indirect draws.
- **Statistics are read back without waiting**, through a ring of three readback buffers, so they
  are up to three frames old. Transparent draws are counted on the CPU.
- **Conservative barriers**: dispatches, fills and copies are fenced by full memory barriers on both
  sides, as the layer's texture barriers are. Cheap at one dispatch a frame.

Fly-over of Dalian Plant (single player, frame cap off, captures off; 6,475 frames past loading):
the cull pass's GPU time is p50 0.02 ms, max 0.04; the scene pass p50 0.19 ms, p95 0.60 (M3.6: 0.19,
0.63). On the spawn screen 136 of 170 live instances are in view, with 304 draws (162,132
triangles, 33 of a coarser level) and 13 transparent draws; at ground level 104 of 111. Dropped
draws: 0.

Checked: `tools/rendvk/reload.txt` on Dalian Plant loads, reloads and quits through the menu with 0
validation errors and 0 warnings; both unloads leave 0 instances; the captures match M3.8's (the
black sea in the flown view is the undrawn water, as before). The D3D9 flavour still builds. Not
checked: Strike at Karkand, a device re-creation (the bins and the pass's pipeline are dropped and
made again, untested), and the MSVC gates (not available on this machine; nothing outside
`Code/RendVk` changed).
