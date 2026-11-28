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
