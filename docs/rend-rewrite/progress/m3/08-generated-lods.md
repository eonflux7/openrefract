# M3.8 Generated levels of detail

Status: see the [index](../m3-native-base.md).

## Scope

- Distance levels of detail are generated from each geom's LOD 0 at import with meshoptimizer
  (decision 10), vendored and pinned as VMA is. Retail's distance LODs are not imported.
- Each generated level records its simplification error, so the culling pass (M3.9) selects by
  projected error.
- A bundled mesh is simplified per part, since its parts move on their own, and borders between
  parts and between materials are locked.
- Skinned meshes keep their bone indices and weights, which simplification preserves because it
  only collapses onto existing vertices.
- The generated levels keep LOD 0's texture coordinates and so read LOD 0's lightmap.
- **Authored LODs as variants.** The LODs the engine selects explicitly are content states, not
  distance levels: a weapon's hide LOD (`SingleFireComp`, `DefaultZoomComp`), the empty RPG
  (`SoldierAnimation.cpp`) and a vehicle's cockpit LOD (`Camera.cpp`). The import layer keeps every
  authored LOD as a variant the adapter selects explicitly, drawn as authored. Automatic selection
  (-1) uses the chain generated from LOD 0.

## Done when

The load-time cost is measured on the M3.13 maps, and the results are cached with the effect cache
if it is too high.

## Notes
