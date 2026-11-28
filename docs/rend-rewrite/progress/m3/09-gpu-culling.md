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
