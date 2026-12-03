# M3.7 Engine adapter

Status: see the [index](../m3-native-base.md). After M3.6's scene API and counters, which it
feeds.

## Scope

The retail layer's side of the frame (the layering rule).

### Replacing the drawer

- In the Vulkan build the `ObjectDrawer` is replaced by an adapter created in its place (the
  `dice.hfe.geom.ObjectDrawer` factory, created by `Renderer::initialize`).
- Its callers reach it through the drawer's hand-built table by offset: the world half's `+0x18`,
  the overgrowth's `+0x38`, and the overgrowth's and undergrowth's `+0x3C`. The adapter keeps every
  slot at its offset, or those callers become typed calls in the same change.
- Code that reads the drawer's fields directly gets a behaviour of its own:
  - the `ObjectDrawer.*` console rows (`Geom/ObjectGeometryConsole.cpp`) log and refuse when set,
    since nothing reads them;
  - the culling overlay (`BF2Render.cpp`, `+0x70` and the counters) shows the adapter's own counts,
    or logs and is skipped.

### The engine-facing half stays recovered code

- The grid queries, the visual update (with its x87 distance arm and the shared alternate-frame
  tick) and the per-object call (`objectDrawerDrawObject`: the decal call, the transform push, the
  absolute transform of part children) move out of `Geom/ObjectDrawer.cpp` by the README's porting
  method and are shared by both flavours.
- So does the ECCore event handler the constructor registers, which switches the visual updates to
  alternate frames (`m_byte0C`).
- The adapter calls them in retail's order (M3.1): the grid query for the visible set, the visual
  updates on its `0x1000` objects, the per-object call, then the same for the draw set.
- Retail's geometry-key sort, occluder volumes and per-geometry `+0x18` walk are not reused. Before
  the sort goes, check that no visual update depends on its order: the comparator is already not a
  strict weak ordering (`[PLATFORM]` in `ObjectDrawer.cpp`), and the soldier reading its weapon's
  LOD (`SoldierAnimation.cpp`) and the vehicles' parts are the cases to read.

### The frame's update

At the deferred point the adapter walks each object's geometry chain (`+0xCC`) and hands the native
scene the frame's update in the scene's own terms: which instances are live, their changed
transforms, part matrices and bones, the variant they draw (M3.8) and whether they draw in first
person. Every translation is the adapter's:

- the geom index and an explicit LOD become the mesh and variant;
- the FOV override, and a bundled mesh of the local player's vehicle in first-person view without
  the top-down camera (`BundledMeshDraw.cpp`, decided every frame), become first person;
- the geometry's flags (`updateFlags` `+0xC0`) become the native states they mean, named here when
  they are read;
- the excluded part becomes a hidden part;
- a bundled mesh whose part 1 holds the zero-matrix marker gets part 0's matrix in every part, as
  retail's draw does (`BundledMeshDraw.cpp`).

Geometries that are not meshes (the compiled roads, whose `+0x18` is `addToRenderQueue`) are logged
once and skipped until M5.

### Registration and changes

- As M3.6 does for static meshes: a template becomes a scene mesh when it is imported, a geometry
  becomes an instance the first time the walk reaches it and is removed in its destructor, and
  removing a mesh removes its instances. The destructors are the only hooks in shared files.
- Changes (geom, explicit LOD, FOV, first person, flags, excluded part, UV transform, opacity) are
  handed over on every touch and compared by the scene, since every drawn instance is touched each
  frame in M3 (M3.6). Setter hooks wait until M6 stops touching statics.

### The drawer's other callers

- The overgrowth and undergrowth occlusion queries (`+0x38`, `+0x3C`) answer "not occluded", which
  is retail's own answer for an empty occluder set (`ObjectDrawer.useOcclusion 0`), until M5.
- The editor's entry points (`+0x1C`, and `+0x20`, which `IRenderer::renderScene` `+0x2C` and
  `slot_0x34` also reach) log `[FRONTIER]` with their qualified name, flush stderr and abort; the
  editor stays on `RendDX9`. No caller of those two `IRenderer` slots exists outside the renderer in
  this tree; callers in other images are not checked.

### Cost of dropping the occluders

Without retail's occluders the engine also runs the visual updates of what they hid: soldiers and
bundles animate, and emitters behind buildings keep spawning. The cost, animation and particles
both, is measured on Strike at Karkand (48 occluder buildings) with bots, on the test port.

## Done when

- On the same fly-over, the D3D9 flavour with `ObjectDrawer.useOcclusion 0` and the adapter give the
  same per-frame counts of visual updates, transform pushes and set members.
- The occluder cost is measured on Strike at Karkand.
- A README section and `Code/RendVk/Adapter/` are in.

## Notes

### 2026-11-29 — the adapter is in

The adapter replaces the `ObjectDrawer` in the Vulkan build (README, Engine adapter):
`Code/RendVk/Adapter/Drawer.cpp`, with `Geom/ObjectDrawer.cpp` in `BF2_REND_VK_REPLACED`. The
engine-facing half moved unchanged into `Geom/ObjectDrawerEngine.{h,cpp}`, which both flavours
build. `BF2Render.cpp` calls the drawer's slots through its table instead of the typed calls of
`renderScene` and `slot_0x34`.

Choices made here, each within the scope:
- **The slots keep their offsets.** The adapter has the drawer's two tables, so the overgrowth and
  undergrowth callers (`+0x38`, `+0x3C`) and the world half (`+0x18`) need no change. Nothing calls
  `setOccluder` (`+0x30`), so the occluder the deferred pass hands on is always null. The slot is
  kept, with the drawer's release-before-store order.
- **No sort.** No visual update reads state that another one writes in the same pass. The weapon LOD
  the soldier reads (`SoldierAnimation.cpp`) is set by the fire and zoom components
  (`SingleFireComp`, `DefaultZoomComp`), by `Soldier` and by that same visual update, none of which
  run another object's visual update. A vehicle's part children get their absolute transform in the
  per-object call, after every visual update of the set. Retail's comparator is not a strict weak
  ordering, so its order was arbitrary anyway. The adapter keeps the grid's order.
- **The frame's update stays per type.** The geometries are told apart by their template's class
  id. Static meshes keep the touch of M3.6 (`StaticMeshDraw.inc`, `StaticMeshScene.cpp`), which
  already makes the translation into the scene's terms. The translations this task lists for bundled
  and skinned meshes (geom and LOD to variant, first person, flags, excluded part, the zero-matrix
  marker, part matrices and bones) have no scene to receive them until M3.11 and M3.12. Those tasks
  write them in their own touches, called the same way. Until then these meshes run their D3D9
  draw halves into the Ra queues, which are emptied without drawing, as in M3.6.
- **The census moved** to `Adapter/Census.cpp` and takes the adapter's two sets. Its counts and
  labels are unchanged.
- **Counts for the comparison.** `BF2_REND_DRAWER_COUNTS=<file>` (both flavours) writes the phase,
  the set sizes, visual updates, transform pushes, and the time in the visual updates and in the
  particle update, one line per frame. It is `[TEMP]` (`RW-rendvk-drawer-counts`), removed by M3.13.

Checked: the fly-over (`flyover.txt` without captures, plus `exec ObjectDrawer.useOcclusion 0`) on
Dalian Plant in single player, 16 players with bots, in both flavours. Per phase, the means, medians
and maxima of the two set sizes, the visual updates and the transform pushes are identical in every
phase from `spawn-screen` to `done` (6,141 frames; `loaded` differs by one frame of load timing). On
the D3D9 side the console row is set; on the adapter it logs that it is not used and changes nothing.
The only skipped class is `0x000C8A8D`, the compiled roads (`CID_RoadCompiledTemplate`).

The occluder cost, on Strike at Karkand in single player with bots, from
`tools/rendvk/karkand-views.txt` with a phase per view and each view held for 300 frames. Measured
in the D3D9 flavour with `ObjectDrawer.useOcclusion` 1 (retail's default) and 0:

| View     | Collision set (on / off) | Non-collision set | Visual updates | Pushes    |
| -------- | ------------------------ | ----------------- | -------------- | --------- |
| overview | 0 / 0                    | 1 / 1             | 0 / 0          | 1 / 1     |
| north    | 297 / 298                | 31 / 31           | 9 / 9          | 222 / 223 |
| east     | 69 / 69                  | 4 / 4             | 0 / 0          | 65 / 65   |
| south    | 164 / 174                | 37 / 43           | 4 / 4          | 139 / 149 |
| west     | 175 / 185                | 31 / 35           | 1 / 1          | 146 / 156 |

The occluders hide at most 16 objects. None of them has the visual-update flag (`0x1000`), so
dropping the occluders adds no animation or emitter work in these views. The visual updates take
0.01 ms per frame and the particle update 0.01 ms (p50) in both runs. Not measured: a soldier or a
running emitter behind a building. No bot stood in these views, so a dense fight is not covered.
The overview, 250 m south of the town and 150 m up, has an empty collision set in both runs: the
grid query culls by distance.

Also checked: `tools/rendvk/reload.txt` on Dalian Plant with the adapter. It loads, disconnects,
loads again and quits through the menu. Both unloads leave the scene with 0 instances, so the
adapter is destroyed at shutdown and its event handler is unregistered. Validation reports 0 errors
and 0 warnings. The D3D9 flavour builds and ran all three D3D9 runs above. Not checked:
- the MSVC gates (`syntaxcheck.cmd` now lists `Geom/ObjectDrawerEngine.cpp`, and
  `object_drawer_occlusion_runtime` includes it), since they are not available on this machine;
- the editor, which never builds the adapter.

`tools/macos/raw_slot_scan.py` has the five new table calls in `BF2Render.cpp` in its baseline. Its
four stale `BF2Render.cpp` rows date from M2 and were not changed here.
