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

### 2026-11-29 — done

The generator is in (README, GPU scene, Levels of detail): `Code/RendVk/Lod/`, with meshoptimizer
v1.3's simplifier vendored in `External/meshoptimizer/` and built as `bf2_rendvk_meshopt`, which is
prelinked into the renderer image. Static meshes use it: `staticIndices` simplifies each geom's lod
0 from the file's positions (kept by `buildVertexBuffers` until then), appends the levels to the
template's index range and gives the geom a variant of its own that carries them. The scene picks
the level per instance.

Choices made here, each within the scope:
- **The choice is made on the CPU for now**, when the scene builds its buckets: the coarsest level
  whose error, scaled by the instance's largest axis and projected at the distance of the variant's
  bounding sphere, is below one pixel of the swapchain's height. M3.9 moves it into the culling pass.
- **Only shared vertices are locked, and small pieces are pruned.** Locking every open border (the
  first try) left level 1 with 89% of the triangles on Dalian Plant, since retail meshes are made of
  separate panels and boxes whose edges are all open. Locking only the vertices a part shares with
  another part brought it to 83%; adding meshoptimizer's prune brought it to 48% (level 2 32%,
  level 3 20%; large buildings such as `constructhouse_01` 39%, `dock_crane` 42%).
- **Positions only.** The error is a distance, so it projects to pixels; attribute-weighted
  simplification would mix units into it. Texture seams are kept by the simplifier as seams.
- **The engine's explicit lod wins:** an instance whose lod was set with `setLod` draws that
  authored lod without levels; every other instance draws lod 0's generated variant.
- **The chain:** levels aim at half the triangles of the one before; it ends after six levels, at
  less than 15% reduction, or below eight triangles. Each level starts from the one before and adds
  its error, and its indices are ordered for the vertex cache.
- Bundled and skinned meshes use the same generator when their import lands (M3.11, M3.12); a
  bundled mesh's parts are its ranges, so borders between parts are locked the same way.

Load-time cost (the done condition), Dalian Plant: 194 meshes simplified into 425 levels in 139 ms
in all over the first load and the reload, about 0.7 ms a mesh; the levels add 0.8 times the
full-detail indices to the pool. Small beside the load, so the results are not cached. The M3.13
maps are measured again at the close.

Checked: `tools/rendvk/reload.txt` on Dalian Plant loads, reloads and quits through the menu with 0
validation errors and 0 warnings; both unloads leave 0 instances; the captures show no holes or
missing pieces. The D3D9 flavour still configures. Not checked: the level draws and triangle counts
in the timing file (a fly-over with timing on), Strike at Karkand, and the MSVC gates (not available
on this machine; nothing outside `Code/RendVk` changed except the root CMake prelink list).
