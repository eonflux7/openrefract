# M5.8 Clustered decals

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
  angle between the surface and the box's axis. A decal attached to an instance applies only to
  pixels of that instance (the shader knows its instance), which replaces retail's clipping to the
  collision face; a world decal (the ground's) applies to the ground and the statics. The ground's overlay (M5.7) is separate: decals
  also project onto the ground through the grid.
- **The adapter.** `IDecalManager` and its templates implemented over native decals: the engine's
  calls create, attach and expire them with retail's settings (time to live, fade distance and the
  rest); the collision-face clipping is not done. `DecalObject::add` drops a decal on an object
  that was not drawn the frame before (M5.1): the adapter answers it from the culling pass's
  visibility bits read without waiting (README decision of 2026-11-28, built here, its first
  reader), not from the engine's walk, and clears the flag each frame as retail's renderer does.
- Capacities from M5.1; the oldest decals are recycled when full.

## Done when

On the M4.7 maps, shooting the ground, statics and vehicles leaves decals that stay on moving
vehicles and fade as the settings say, validation-clean, with the grid's and the decals' GPU cost
recorded in a firefight.

## Notes

### 2026-11-30 — decisions before building

The owner chose tile and slice bitmasks for the froxel grid over a fixed list per cell (decision
16): a vehicle hit by a machine gun can hold 32 decals plus the ground's in one cell, which a fixed
list overflows, and lists filled with atomics have no stable order for overlapping decals. Attached
decals are placed on the GPU from their instance's transforms, and world decals apply only to
instances that take them.

### 2026-12-01 — done

Built as the scope and decision 16 say (README: Froxel grid, Decals):

- **The grid** (`Froxel/`, `Shaders/froxel.slang`, `froxelbin.slang`): 32 x 18 tiles by 48
  logarithmic slices to the view's range, a bit per item in each tile and slice; it knows no decals.
- **Decals** (`Decal/`, `Shaders/decal.slang`, `decalcull.slang`): 2,048 boxes, the oldest recycled;
  the CPU uploads a record when a decal is added and the age-ordered list when it changes; one
  workgroup places, fades and culls them each frame with the scene's transforms and keeps the
  order. Surfaces apply them before lighting: `meshShade` for every material that takes decals (all
  but blended), `psGround` after the overlay. Memory: about 0.9 MB (records 320 KB, items 256 KB,
  bounds 128 KB, the grid's words 160 KB), within M5.1's 4 MB.
- **The adapter** (`Adapter/Decals.cpp`, hooks in `DecalObject::add`, `freeRecord` and `resetPool`):
  retail's pool, rings, ids and ages stay; each record is a native decal attached to the hit
  geometry's instance (a part's joint for a vehicle's part) or, for the ground's object, a world
  decal that the ground and the static meshes take. Retail's collision-face clipping is not done.
- **Visibility bits** (`gpuscene::wasVisible`, the 2026-11-28 decision): add's drawn-last-frame test
  and the visible flag retail's renderer cleared each frame read them.

Vanilla gives small-arms fire no decal on the terrain's materials (sand, gravel, grass and dirt
mark only under explosions, grenades and missiles: `materialManagerSettings.con`), so bullets leave
holes on statics, tarmac and vehicles but not in the ground; retail drew none there either.

**Checks.** `tools/rendvk/decals.txt` (new: Dalian Plant, single shots around the spawn, then three
minutes of the bots' fight) passes, validation 0 errors and 0 warnings; with
`BF2_REND_VK_DECAL_DEBUG=1` the decals show where the shots landed. The owner played a session
through `tools/rendvk/play-spawned.txt` (new; the Linux host now hands the input to the player when
a script ends, with `BF2_INPUT_SCRIPT_REAL_FOCUS=1`): decals look right on static meshes; 237 decals
were added, 5 of them on the ground (explosions). `reload` passes, validation 0 errors and 0 warnings. The D3D9 flavour still compiles
(`rend-d3d9-check`). Not checked by a script: decals following a moving vehicle (the joint path is
built and the first attached decals were made, but no run watched a hit vehicle drive), and the
fade at retail's 50 m.

**Cost** (`--timing`, decals.txt, the fight phase with up to 62 live decals, ms p50 / p99 / max):
the decal pass 0.02 / 0.02 / 0.04, the binning 0.00 / 0.00 / 0.01, the CPU side 0.02 / 0.04 / 0.11.
The surfaces' cost of walking the cell's words is inside the scene pass and was not split out.
