# M5.7 Clustered decals

Status: see the [index](../m5-world.md). After M5.1.

## Scope

Projected decals on any surface, and the froxel grid (decision 6).

- **The froxel grid.** The view's frustum cut into cells in screen tiles and depth slices; a compute
  pass bins a list of bounded items into it each frame, and a shader finds the items at a pixel. Its
  sizes and depth slicing are chosen for M6's lights as well; it knows no decals.
- **Decals.** An oriented box, a material (colour, normal, roughness, coverage), a fade and a
  lifetime, in world space or attached to an instance (its transform, joints followed as the
  instance's are). Surfaces whose material accepts decals (a material property, on by default for
  opaque surfaces) apply the decals at a pixel to their inputs before lighting, fading with the
  angle between the surface and the box's axis. The ground's overlay (M5.6) is separate: decals
  also project onto the ground through the grid.
- **The adapter.** `IDecalManager` and its templates implemented over native decals: the engine's
  calls create, attach and expire them with retail's settings (time to live, fade distance and the
  rest); the collision-face clipping is not done.
- Capacities from M5.1; the oldest decals are recycled when full.

## Done when

On the M4.7 maps, shooting the ground, statics and vehicles leaves decals that stay on moving
vehicles and fade as the settings say, validation-clean, with the grid's and the decals' GPU cost
recorded in a firefight.
