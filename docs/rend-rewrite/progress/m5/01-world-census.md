# M5.1 World census

Status: see the [index](../m5-world.md).

## Scope

Before building, find out what each M5 system gets from the content and the engine. Read the code
and run the M4.7 maps; extend `tools/rendvk/` with a census script over all 22 levels' archives
where the content answers the question.

- **Scene** (decision 10). What the engine's walk decides each frame for the scene, and how much of
  it is plain distance and fade (which the GPU can decide from per-instance parameters) against flags
  only the engine sees; touches per frame on the M4.7 maps and how many of them changed anything
  (transform, lod, fade, visibility). This sets what M5.2 hands over as changes.
- **Trees** (decisions 1, 2). The tree objects per level (counts, which size the culling: a flat
  pass over every instance or a coarser level first), their templates and the materials and
  techniques the templates carry (leaf and `tile_` trunk), their triangle and card counts, texture
  sizes and alpha use; `Overgrowth.con`'s settings (view distance and the rest) and
  `OvergrowthShadowmap.raw`, and whether its baked visibility is worth importing beside M6's
  cascaded shadows. Whether any vanilla level holds generated overgrowth, and whether
  anything in the game image calls the overgrowth after load besides its render (the occlusion
  queries, the editor's exports).
- **Undergrowth** (decision 3). `Undergrowth.cfg`'s materials and types, `Undergrowth.raw`'s size and
  mapping, `Undergrowth.dat`'s meshes; densities, ranges, sway and terrain colour scale; how a
  type's density turns into placements in retail, so the scatter's density means the same amount of
  grass. Which levels ship undergrowth.
- **Overdraw** (decisions 3, 4, 10). How many layers of cut-out grass and leaves a pixel shades in
  retail's views on the M4.7 maps (ground level in grass, looking through tree crowns), so M5.2 knows
  whether cut-out surfaces need a depth prepass.
- **Roads** (decision 5). Compiled roads per level: meshes, vertex counts, materials and textures,
  their texel density along and across the road, how far above the ground their vertices lie
  against the cluster's heights, and the largest area they cover. That sets the overlay's finest
  texel, its level count and its memory. Editable roads: editor only or not.
- **Decals** (decision 6). Who creates decals and how (`IDecalManager` callers in the game image:
  hits, explosions, footprints), their templates, sizes, lifetimes and counts in a firefight, and
  what they attach to (`DecalObject`: the hit object, its collision face).
- **Particles** (decisions 7, M5.10, M5.11). The engine's calls into `IParticleSystemManager` and the
  particle systems (create, attach, move, stop, query), and whether the engine reads anything back
  (alive, finished, bounds), which the adapter then answers from the emitters' CPU state.
  Every vanilla particle template by type (the five instance types, trails, mesh particles, the
  NSA systems): the fields each uses, its curves, its blend, collision, light and texture use. The
  live particle and emitter counts in a firefight (bots, vehicles, artillery).
- **Water** (decision 8). The water statics per level, their materials and extents; the terrain
  object's water settings (`Sky.con`); the sea-water level (M4.1); whether any water lies off the
  sea level (lakes, rivers).
- **Memory and budgets.** From the above, each system's GPU memory on the M4.7 maps and a target for
  it on mid-range GPUs, set before the task that builds it.

## Done when

The notes answer each point with evidence, give each later task its numbers (overlay resolution and
levels, scatter densities and range, the scene's instance counts and changes per frame, overdraw, particle and decal capacities, budgets), and list the engine
calls each adapter keeps.

## Notes

### 2026-11-30 — done

Evidence: the code named below; `tools/rendvk/world_census.py` (new) over all 22 levels' `server.zip`
and `client.zip` and the shared archives as `ClientArchives.con` and `ServerArchives.con` mount them
(boosters included), with `--overdraw` on the three M4.7 maps; and temporary counters in the Release
Vulkan build (not committed): the GPU scene's changes per frame in the timing file, the overgrowth's
adopted objects at load, and once a second the particle manager's live systems and pool records and
the decal manager's objects, records and adds. Runs (`tools/rendvk/run.py --timing`, 1280x800, RTX
2060, effects quality high): the three M4.7 fly-overs (each exit 0, no `[FRONTIER]`) and
`firefight.txt` (new), Dalian Plant with the player spawned at Construction Site (the bots
only start once a human has spawned; a first Karkand attempt from the spawn screen saw no bot move)
and the camera circling 70 m over the plant for four minutes of fighting (28,218 presents, validation
0/0, exit 0). The firefight's own scene counts, per frame: 96 / 165 / 180 touched, 6 / 10 / 13
transforms, 0 / 2 / 6 opacity changes, 276 / 466 / 646 joints (the bots), at most 5 shown or hidden.

**Scene.** The engine's walk decides, each frame, in this order (`ObjectManager::getObjectsFromGrid`,
`cullAndAddObjectHierarchy`, `setCullFade`; `ObjectDrawerEngine.cpp`; the adapter's deferred pass;
`Mesh/*Draw.inc`):

| Decision | Inputs | GPU can decide it |
| -------- | ------ | ----------------- |
| frustum (the collision and no-collision grids, then each wholly-visible object) | position, visual radius | yes |
| distance cull and fade: fade 1 inside 0.8 t, 0 beyond 1.2 t or beyond (far plane + r)², between them rate-limited by 4 × the frame's time, where d² = \|camera − p\|² − r², t = max(π r² c² zoom × 10, zoom × minCull²), r = visual radius × the template's cull-radius scale, c = 4 (5 for soldiers and player-controlled objects; children of those inherit it) | distance, per-instance radius and constant, the view's zoom and far plane | yes, with the radius and the constant per instance and zoom and far plane per view; the rate limit needs a fade state per instance on the GPU, or is dropped (a stateless fade differs only on a camera jump or a zoom) |
| the hierarchy: children are walked only under a parent that passed | the object tree | no: handed over as a hidden flag |
| `OFIsVisible`, `OFIsDisabled`; the render switches (static meshes, roads, overgrowth) | engine flags, console | no: flags, changed rarely |
| the lod the engine sets (`setLod`), the bundled destroyed state, the first-person decision, the sun factor, joints | engine state | no: per-instance changes |

On the fly-overs, per frame (p50 / p95 / max):

| Map | Instances registered | Touched | Shown | Hidden | Transforms | Opacity | Fading | Variant, baked, visibility | Joints |
| --- | -------------------- | ------- | ----- | ------ | ---------- | ------- | ------ | -------------------------- | ------ |
| Dalian Plant | 258 / 447 / 448 | 39 / 130 / 206 | 0 / 1 / 81 | 0 / 1 / 82 | 0 / 6 / 10 | 0 / 5 / 20 | 0 / 5 / 13 | 0 | 0 / 63 / 89 |
| FuShe Pass | 303 / 468 / 494 | 64 / 130 / 169 | 0 / 2 / 98 | 0 / 2 / 54 | 0 / 3 / 17 | 0 / 5 / 10 | 0 / 5 / 9 | 0 | 3 / 62 / 103 |
| Karkand | 703 / 750 / 750 | 115 / 182 / 210 | 0 / 3 / 153 | 0 / 3 / 61 | 0 / 2 / 2 | 0 / 7 / 13 | 0 / 7 / 13 | 0 / 0 / 1 | 3 / 75 / 103 |

The scene registers instances lazily (at their first touch), so "registered" undercounts: the levels
place 641 to 3,477 objects (`StaticObjects.con` and `OvergrowthCollision.con`, trees included; FuShe
Pass the most), plus the vehicles and soldiers. Nearly every touch repeats the frame before: the
changes the walk makes are a handful of transforms and fades a frame, the joints of the animated
meshes, and bursts of shown and hidden instances when the camera jumps. No variant or baked input
changed in any frame (no engine `setLod` on these runs). So M5.2 hands over: instances at load (all
of them, not at first touch), a hidden flag for what the engine's flags and hierarchy hide, the
distance and fade parameters above per instance, the transforms and joints as they change, and the
first-person layer; and the GPU decides the frustum, the distance cull and the fade. A flat pass of
one thread per instance suffices: under 5,000 persistent instances per level.

**Trees.** Every vanilla tree is a placed object with `Object.isOvergrowth 1`, from two files the
game runs: `StaticObjects.con` (hand-placed) and `Overgrowth/OvergrowthCollision.con` (the editor's
generated overgrowth, exported as objects with transforms that carry rotation and scale; Init.con's
game branch runs it). 143 to 2,515 per level (Dragon Valley; FuShe Pass 2,392, Zatar Wetlands 1,912,
Daqing Oilfields 1,902), 3 to 22 templates per level, 65 templates in all; at most 89 in a 64 m cell
and 1,440 within 500 m of one spot. The load log confirms the adoption on all three maps: 752, 2,392
and 747 objects adopted into 36, 97 and 27 patches of 128 m, exactly the census's counts. Retail's game
image only adopts them (`addStaticObjects`: patch instances, `setComponent(IID_IGeometry, 0)` on the
object); generation (`populatePatch`, `regeneratePatches`) runs only with `Overgrowth.editorEnable`,
which only the editor's Init branch sets, and `Overgrowth.raw`'s paint drives nothing in the game. In
the Vulkan build the adoption still runs and the render is skipped, so no tree draws today.

`Overgrowth.con`: view distance 500 m on 17 levels (Songhua Stalemate 250, Great Wall 400, Daqing 510,
Clean Sweep 600, Wake Island 601, Taraba Quarry 900; Blue Pearl has none), scale 1, close-distance
percentage 0.15 (Daqing 0.12): full geometry within zoom × quality × 0.15 × view distance (75 m at
high), scaled per geometry by clamp((radius × 0.2)², 0.3, 1); the `_lod` cells beyond, out to the view
distance.

Templates (`tools/rendvk/world_census.py`'s table): lod 0 has 103 to 12,859 triangles (median 745;
the booster's `xp2_harvestclutster01` 12,859, the rest under 4,000), a second lod on most, and a
`_lod` template of 6 to 723 triangles (median 58) that only the overgrowth's cells draw. Leaves are
all technique `base` with alpha test (alpha mode 2, 63 materials) on one DXT5 texture of up to 1024²;
trunks are `basedetail` or `basedetailndetail` (opaque, `tile_` bark up to 2048 x 512 DXT5 or DXT1,
the shared `nccolor`). The trees' textures, with their `_lod` ones, are 5 to 18 MB per level, loaded
already as static-mesh textures. Retail sways the leaves in the vertex shader (`RaShaderLeaf.fx`): every
vertex moves by sin(t / (R + y) × (wind + 5)) × (R + y)² / 1024, with R the object's radius, y the
vertex's height and the wind the `WindManager`'s at the tree; the vertex's w is a baked leaf occlusion
that scales the sun and ambient. So M5.4's weights for trees come from the height alone, as planned.

`OvergrowthShadowmap.raw` (one byte per primary sample) is sampled at each tree on adoption and scales
the tree's sun by f² and its ambient by f (`StaticMeshDraw.inc`'s vegetation arm). At the trees it
averages 0.86 to 1.0; fewer than 1.1 % of trees fall below 0.5, but on Kubra Dam 42 % and on Dalian Plant
27 % are below 1. It is worth keeping as the instance's visibility (sun f², sky f): two floats the
record already has, set once at load, darkening the valley trees beyond M6's cascades; M6 decides
whether the cascades replace it near the camera.

After load the game image calls the overgrowth only from its render, the light manager's shadow
collection (`collectShadowGeometry`, M6's), VideoOptions' quality scale and its console; the exports
are the editor's (`TerrainEditable`). The drawer's occlusion queries: +0x3C is called only by
`UndergrowthSystemRender.cpp`, +0x38 by nothing outside the drawer, and both renders are skipped in
the Vulkan build, so nothing asks today and nothing will once M5.7 replaces the undergrowth.

**Undergrowth.** Every level ships it: `Undergrowth.cfg` (the editor's source), `Undergrowth.dat`
(what the game loads: materials, types, meshes with atlas UVs, version 2), `Undergrowth.raw` (one
material id per primary sample: 1025², 513² on Karkand and Blue Pearl) and `UndergrowthAtlas0.dds`
(2048 x 256 DXT5). Settings: view distance 50 m on 16 levels (Karkand 30, Dragon Valley 40, Daqing,
Highway Tampa and Mashtuur City 75), fading out over the last half (`ViewDistanceFadeScale` 0.5),
times 0.5 / 0.75 / 1 by the video quality; `PatchSubdivide` 15 (cells of 17.07 m); `SwayScale` 0.15
(0.1 on two), `TypeSwayScale` 0.2 to 0.6; `AlphaRef` 0.15 to 0.19; 2 to 19 types per level, all
`TerrainColorScale` 1 bar a few; `RandomSizeScale` 0.1 to 1.3.

Placement (`UndergrowthSystemRender.cpp` 1030 to 1180): per cell and type, a lattice of
floor(√density × cell)² points, each jittered by ±variation / √density, kept where the density map's
texel equals the material's id and the ground's normal y lies in the type's slope range; size from
the random range, a rotation from a table of 32, rebased on the ground's normal. So a type's density
is instances per m² (floor makes it 0.84 to 1.0 of the nominal; the scatter uses floor(√d × 17.07)² /
17.07²). The busiest material has 0.34 to 3.37 instances per m² (Clean Sweep and Karkand over 3); within
the view distance of a level's busiest spot retail places 1,000 to 28,000 instances (Daqing 28k at
75 m, Clean Sweep 20k, Mashtuur 17k, Taraba 16k; Dalian 11k, FuShe 10k, Karkand 5k), and 0.01 to 2.9
million over a whole map.

**Overdraw** (`world_census.py --overdraw`, a 320 x 200 raster at 55 degrees vertical; fragments per
covered pixel, mean / p95 / max; "geometry" every triangle over the pixel, "passing" those whose texel
passes the alpha test at the mip the pixel's footprint picks):

| View | Covered | Geometry | Passing | Passing per screen pixel |
| ---- | ------- | -------- | ------- | ------------------------ |
| Dalian grass, standing, level | 0.38 | 7.2 / 22 / 41 | 2.7 / 7 / 16 | 1.0 |
| Dalian grass, prone | 0.38 | 9.0 / 38 / 164 | 4.2 / 19 / 57 | 1.6 |
| FuShe grass, standing, level | 0.45 | 11.7 / 35 / 65 | 4.8 / 16 / 35 | 2.2 |
| FuShe grass, prone | 0.46 | 12.8 / 53 / 226 | 6.8 / 27 / 133 | 3.1 |
| Karkand grass, standing, level | 0.42 | 11.3 / 29 / 48 | 4.7 / 13 / 26 | 2.0 |
| Karkand grass, prone | 0.45 | 16.7 / 80 / 175 | 7.0 / 29 / 96 | 3.2 |
| Dalian birch stand, eye height, 8 headings | 0 to 0.52 | 2.7 to 6.7 / up to 17 / 36 | 1.6 to 3.6 / up to 8 / 20 | up to 1.5 |
| FuShe pine stand | 0.26 to 0.56 | 3.9 to 5.8 / up to 13 / 26 | 2.3 to 3.7 / up to 9 / 20 | up to 2.1 |
| Karkand olive grove | 0.07 to 0.75 | 1.4 to 5.6 / up to 16 / 34 | 1.3 to 3.5 / up to 9 / 23 | up to 2.6 |

The grass is retail's busiest material placed by retail's rules on flat ground out to the view
distance; the stands are every tree within 150 m of the centre of the 64 m cell with the most leaf
area, at lod 0. With alpha test and no prepass, a pixel in grass shades 7 to 17 fragments on average
(2.7 to 5.3 per screen pixel) and up to 80 at p95 lying down, through crowns 3 to 7 (p95 up to 17).
That asks for the cut-out prepass in M5.2: depth only, with the alpha test, then one shaded fragment
per pixel.

**Roads.** Compiled roads (`CompiledRoads.con`, version 1.4 meshes, all parsed to their last byte): 10
to 90 roads per level (Wake Island none), 16k to 150k vertices, 6k to 118k m² (Blue Pearl to Road Rage),
spread over the whole map (bounding boxes up to 2,040 m); the largest single road 23k m² spanning
640 x 2,035 m. Their vertices lie on the cluster's ground: at most 0.14 m from it, p99 under 0.03 m on
every level (the compiler drapes them on the primary's triangles). Each template's
`_compiled.dat` holds two textures (a primary and a detail; 512² DXT3 or DXT5, a few 128² or 256²
markings, one 512² ARGB detail), a blend factor of 0.85 (1 on Great Wall's), a fade-off of 200 to 300 m
and a priority; vertices carry two UV sets and an edge alpha. The primary UV is 4.7 to 5 m per unit
across and along (roads are 5 m wide in their templates; some 10 to 15 m, up to 30 m along on Road
Rage), so the primary texture is about 1 cm a texel (512 over 5 m); the detail texture's second UV
repeats every 10 m. Editable roads are editor only: the `RoadTemplate` scripts are wrapped in
`if v_arg1 == BF2Editor`, and the game runs only `CompiledRoads.con`.

**Decals.** BF2.exe creates them in three places: `GameLogicCollision::doImpact` (a projectile or
collision hit with a decal template: on the hit object's `DecalObject` with its collision mesh and face,
or on the ground's one, which `GameLogic` creates at start with no owner), `PlayerControlObject`'s
player tag (`enablePlayerDecal`: one decal per mount point on the driver decal object, removed by id)
and `ArmorGLComp` (clears an object's decals when it turns destroyed). Every client `SimpleObject` with
collision gets a `DecalObject` (`createClient`) and releases it on destruction. There are no
footprints. Templates: 34 (`Effects/decals`): bullet holes of 0.027 to 0.08 (size, with a random
0.002 to 0.005), 27 of them animated (frames in the decal atlas, 2048 x 256 DXT5), explosion marks
of 0.9 to 16; none static. Retail's limits: a pool of 2,048 records, a ring of 32 per object and 64 for
the ground, 512 templates, time to live 20 s, fade distance 50 m (no content sets them). One engine
contract M5.9 must keep: `DecalObject::add` drops a non-static decal on an owned object that was not
drawn the frame before (`m_wasVisible`); the walk sets the flag (`objectDrawerDrawObject`, decal object
+0x0C) and retail's decal renderer clears it each frame (`DecalRenderer.cpp` 341). With the render path
skipped the Vulkan build never clears it, so every object counts as drawn. In the firefight (once a second over 270 s, p50 / p95 / max): 7 / 16 / 20 decal objects
holding decals, 19 / 81 / 92 live records of the 2,048, 0 / 7 / 13 adds a second.

**Particles.** The engine's calls (BF2.exe, `EffectBundle.cpp`, `WheelEffectBundle`, `Player.cpp`,
`ServerGameLogic.cpp`, `ParticleSystemTemplates.cpp`; the renderer's `BF2Render.cpp`, `VideoOptions`,
`ResourceManager`):

| Call | Where | Reads back |
| ---- | ----- | ---------- |
| `createParticleSystem(type, name)`, the templates' setters | template load | the template |
| `createInstance`, `removeInstance` | effect bundles | the instance |
| instance +0x38 (the parent matrix pointer), +0x78/+0x7C (age scale, read then written), `setEffectController` | bundle start | the age scale |
| +0x0C start (first person), +0x10 stop, +0xA8 first person, the FOV override byte (+0x08), `setPaused` | bundle state | no |
| +0x58, +0x60, +0x68, +0x70, +0x78, +0x80 (alpha, emit scale, emit speed, emit direction, age, start age), +0x48 collision plane, +0x4C/+0x40 speed | bundle setters, wheels | no |
| `setPlayer`, `setMaterial` | gas clouds | no |
| `getInstances`, then each instance's `getTemplate` (gas cloud type, damage, blur times), `getPosition`, `getGasCloudRadius` | `Player::updateGasCloud`, every frame | yes: the live systems' positions and radii |
| `togglePause` | pause | no |
| `update`, `onPathDraw`, the frame's begin and end, `applySettings`, pre/post load, unload | renderer | no |

So the adapter answers the gas-cloud scan and the age scale from the emitters' CPU state; nothing
reads alive, finished or bounds. Templates, all archives (`world_census.py`'s table):

| Class (type) | Templates | Notable |
| ------------ | --------- | ------- |
| SpriteParticleSystem (0) | 1,283 | 1,057 sorted, 226 additive; 329 collide; 754 animated (atlas frames); 89 velocity-aligned; 391 to 1 light-map intensity offset; 34 wind-affected; 122 local space; 8 forced to the water surface |
| MeshParticleSystem (1) | 96 | 52 alpha-blend, 44 additive; 82 collide; never write depth; 10 meshes (sparks, shards, splinters) |
| TrailSystem (2) | 14 | 3 planes on 11; smoke trails and boat wakes |
| ParticleSystemEmitter (3) | 43 | systems emitting systems; 41 collide |
| NonScreenAlignedParticleSystem (4) | 36 | 26 forced to the water surface (ripples, foam) |

Every curve (size, transparency, colour blend, rotation, gravity, air resistance, emit speed) is a
cubic of the normalised age, four coefficients; the import writes small tables from them. Retail's
pools at high effects quality: 1,000 sprite, 700 mesh, 600 trail, 400 emitter and 1,000 NSA records
(300 to 500 each at lower qualities). In the firefight (once a second over 270 s, p50 / p95 / max): 167 / 261 / 306
live systems, sprite records 33 / 279 / 434 (531 at the worst frame), mesh particles 0 / 39 / 106 (115),
trail points 0 / 12 / 24, emitter records 3 and NSA records 4 at most. Retail's pools were never more than
half full; artillery and a bigger fight (64 players) would raise this, so the capacities take a margin.

**Water.** Statics under `objects/water/` (flat planes, technique `base`, `watertemp.dds` and the
specular table) on 7 levels, all above the sea: Dragon Valley's lake (530 x 470 m, 41.5 m above the sea),
FuShe Pass's three river steps (4.4 to 52.9 m above) and a pool, Mashtuur City's 128 m plane (89 m
above), and 30 x 16 m pools on Gulf of Oman, Harvest (5), Road Rage (2) and Taraba (2). `Water.con` sets
the renderer's scroll, animation speed, colour, specular colour and power, fog colour and range, and
the terrain's water sun intensity (`Sky.con` repeats the last). The sea-water level (20 to 167 m)
covers 0 % of the primary's ground on Great Wall, under 3 % on 7 levels, 12 to 61 % on 12, and 95 % on
Wake Island; so the sea plane is wanted wherever the ground dips below it, which is every level but
Great Wall (drawing it there costs nothing visible). Underwater: soldiers swim at the surface and the
camera goes under only briefly; recorded, not handled (M5.12).

**Memory and budgets** (on the three maps; mid-range cards of 6 to 8 GB; each task measures its own):

| System | What | Estimate | Target |
| ------ | ---- | -------- | ------ |
| Scene (M5.2) | 208-byte records for every placed object at load, the transient stream, bins, the sort | 3,500 x 208 B = 0.7 MB persistent; 64k transient = 13 MB | 32 MB |
| Trees (M5.5) | instances in the scene; their textures are the static meshes' (5 to 18 MB, counted there) | under 1 MB | 1 MB |
| Impostors (M5.6) | one octahedral atlas per template, colour with alpha and normal with depth, 8 x 8 frames | 22 templates x 512² x 2 x 4 B x 4/3 = 62 MB uncompressed, 15 MB in BC7 | 32 MB |
| Scatter (M5.7) | density layers (one R8 texel per primary sample), the transient instances | 1 MB a layer; 28k (retail's most) to 64k instances in the transient stream | 8 MB besides the stream |
| Ground overlay (M5.8) | clipmap levels of colour, normal, roughness and coverage, 8 B a texel | 1024² levels from 4 cm (41 m) to 64 cm (655 m): 5 levels, 40 MB; from 2 cm, 6 levels, 48 MB | 48 MB |
| Decals (M5.9) | boxes, the froxel grid and its lists; the atlas is loaded already | 2,048 x 64 B; a 32 x 18 x 48 grid with 32 indices each, 3.5 MB | 4 MB |
| Particles (M5.10) | particle state, emitters, sort keys | 64k particles x 64 B = 4 MB, emitters 1k x 256 B, sort keys and indices 1 MB | 16 MB |
| Water (M5.12) | copies of the opaque colour (RGBA16F) and depth | 12 MB at 1280 x 800, 25 MB at 1080p, 44 MB at 1440p | 48 MB |

About 190 MB in all, 2 to 3 % of a mid-range card, next to the terrain's 43 MB (M4.7).

**Numbers for the later tasks.**

| Task | Numbers |
| ---- | ------- |
| M5.2 | under 5,000 persistent instances; per frame a handful of transforms and fades, joints, bursts of up to 150 shown on camera jumps; per-instance cull radius and constant (4, or 5 for soldiers and vehicles), the view's zoom and far plane per frame; a cut-out prepass; a flat cull pass; the sort sized for the transparent parts (5 / 7 / 17 a frame) and the particles, 64k keys |
| M5.4 | leaves alpha-tested at 0.5 (grass 0.15 to 0.19); tree sway from the height alone ((R + y)², retail); grass sway per vertex from `Undergrowth.dat` (0 at the root) times `TypeSwayScale` and `SwayScale` |
| M5.5 | 143 to 2,515 trees per level; adopt as retail (`addStaticObjects`), with visibility from `OvergrowthShadowmap.raw` (sun f², sky f); full geometry to 75 m, the levels beyond to the overgrowth's view distance (250 to 900 m) |
| M5.6 | 65 templates, 3 to 22 per level; lod 0 103 to 12,859 triangles; impostors within 32 MB |
| M5.7 | density d gives floor(√d × 17.07)² / 17.07² instances per m²; busiest material 0.34 to 3.37 per m²; view distance 30 to 75 m, faded over its last half; 1k to 28k instances in range at retail's distances |
| M5.8 | roads cover 0.6 to 2.9 % of the map, spread over all of it; retail texture 1 cm a texel across a 5 m road; finest overlay texel 2 to 4 cm, 1024² levels out to the 300 m fade: 5 or 6 levels, 40 to 48 MB; vertices on the ground (0.14 m worst) |
| M5.9 | 92 live decals at most in the firefight against retail's 2,048-record pool: a capacity of 2,048 boxes, the oldest recycled; up to 13 adds a second; boxes of 3 cm to 16 m; lifetime 20 s, fade at 50 m |
| M5.10 | 531 sprite and 115 mesh particles, 306 systems at most in the firefight; capacity 64k particles (100 times the firefight, 16 times retail's 4,000 pooled records), 4,096 emitters |
| M5.11 | 1,472 templates of five classes; cubic curves; the gas-cloud scan and the age scale read back |
| M5.12 | sea plane on every level; 7 levels with lakes, rivers or pools off the sea level, all flat planes |

**Engine calls each adapter keeps.**

- Overgrowth (M5.5): `Overgrowth.con`'s console (view distance, scale, close distance, `path`,
  `preLoad`), the adoption at load (`preLoadResources`, `addStaticObjects`) and the unload; the
  quality scale VideoOptions sets; `collectShadowGeometry` stays M6's. Render, cells and atlas go.
- Undergrowth (M5.7): `Undergrowth.load` and the unload, VideoOptions' view-distance scale and simple
  shader switch; the drawer's +0x3C goes with the retail render.
- Roads (M5.8): the compiled road objects and their geometry class (`RoadCompiled`, the walk's
  hand-over), `renderer.drawRoads`, the template's textures, blend, fade and priority.
- Decals (M5.9): `IDecalManager` (`createClient`, `addTemplate`, `update`, the time-to-live and fade
  setters, the deletion queue), `DecalObject`'s add, remove, clear, release and `setVisible`, with the
  visibility flag cleared each frame after the draw as retail's renderer does; VideoOptions' enable.
- Particles (M5.10, M5.11): the table above, with the gas-cloud scan's `getInstances`, `getTemplate`,
  `getPosition` and `getGasCloudRadius` and the age scale answered from the CPU emitters.
- Water (M5.12): the terrain object's water settings and `Water.con`'s renderer verbs (kept since M4.6),
  the water statics' template flag.

Not checked: retail's own frames (the overdraw is rasterised from the content, not measured in the
D3D9 flavour); the booster levels in a run; vehicles' and artillery's particle counts beyond what the
firefight's bots made.
