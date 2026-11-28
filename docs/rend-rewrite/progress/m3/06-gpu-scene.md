# M3.6 GPU scene

Status: see the [index](../m3-native-base.md).

## Scope

The persistent native scene (decision 2).

- Instances are registered once with their geometry, material instances per part, bounds, levels
  of detail and transform, in GPU buffers.
- Static data (geometry, materials, bounds, a transform that does not change) is uploaded once.
  Each frame only the adapter's update travels: the live list and the changed matrices.
- The scene's API names no retail concept. Registration, removal and changes come from the adapter
  (M3.7).
- Static meshes move onto it, and their per-frame draw walk (`drawVanilla`) and the streaming
  preload scan leave the Vulkan build.
- The counters come first: live instances and changed matrices per frame, per mesh type, on a
  populated map with bots and vehicles.

Invariants:

- Matrices are copied during the frame's update, never read later through the pointers retail
  keeps (the frame interpolator restores the real transforms in `postRender`).
- Each instance keeps its previous transform (motion vectors, M6).
- Every instance needs an update to draw in M3, because hiding happens on object flags that only
  the engine's walk sees (the object cache, a destroyed object's `OFIsVisible`; M3.2 notes). M6
  decides how statics leave the per-frame list.
- A map unload empties the scene: the reload script requires exactly zero instances, cached
  objects included.

## Done when

Static meshes draw from the scene, `drawVanilla` and the preload scan are out of the Vulkan build,
the counters report on a populated map, and a map unload leaves zero instances.

## Notes
