# M3.13 Close

Status: see the [index](../m3-native-base.md). After every other M3 task.

## Scope

On Dalian Plant, FuShe Pass (clouds, hills) and Strike at Karkand (a 513 grid, a town, 48 occluder
buildings), with bots and vehicles:

- the scripted fly-overs, validation-clean with synchronization validation, each with a long shallow
  view for the transparent bucket;
- Release frame times against M2.11's, with the CPU parts listed, including the adapter and the
  visual updates;
- a map reload with the zero-instance check;
- the menu over the scene;
- the D3D9 flavour still builds.

No map draws trees until M5, since every vanilla tree is overgrowth.

## Done when

All of the above pass, the milestone summary is written, and the close reports whether M3.10's load
log found compact terrain in any vanilla level.

## Notes

### 2026-11-29 — done

Runs: single player (`--singleplayer-map`, 16 players with bots), 1280x800, RTX 2060 (driver
620.73.04), warm effect cache, a copied profile state per run. Every run ended with exit 0 and
without a `[FRONTIER]` or a crash, and every level unload left the GPU scene with 0 instances.

**Scripts.** `tools/rendvk/flyover.txt` (Dalian Plant) gains a long shallow view across the plant
after the M2.11 path, which is unchanged, and now quits through the in-game menu so that the device
logs its validation count. `tools/rendvk/fushe-flyover.txt` and `tools/rendvk/karkand-flyover.txt`
are new: an overview, a pass, held views (the cloud layers and the hills on FuShe Pass, the four
town views of `karkand-views.txt` on Karkand), a long shallow view, a still view and a full turn at
eye height, the in-game menu over the scene and the menu's QUIT. The overviews are low because
everything beyond the engine's far plane is not drawn: a first try from 600 m over FuShe Pass, and
from 160 m over Karkand (view distance 140 m), showed only terrain and sky.

**Synchronization validation** (RelWithDebInfo, `BF2_REND_VK_VALIDATION=1`,
`VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true`, `VK_KHRONOS_VALIDATION_SYNCVAL_FULL_VALIDATION=true`):

| Run                   | Presents | Validation             | Scene at unload           |
| --------------------- | -------- | ---------------------- | ------------------------- |
| Dalian Plant fly-over | 9,297    | 0 errors, 0 warnings   | 388 meshes, 0 instances   |
| FuShe Pass fly-over   | 6,485    | 0 errors, 0 warnings   | 427 meshes, 0 instances   |
| Karkand fly-over      | 6,353    | 0 errors, 0 warnings   | 493 meshes, 0 instances   |
| `reload.txt` (Dalian) | 6,021    | 0 errors, 0 warnings   | 0 instances at both unloads |

The transparent bucket filled on every map: at most 27 transparent draws a frame on Dalian Plant,
22 on FuShe Pass and 19 on Karkand, from the pass and the long shallow views. The cloud layers
draw on FuShe Pass. The soldiers in view were few (at most 3 or 4 skinned objects a frame), and the
bundled meshes up to 24.

Screenshots from these runs: [close/dalian-flyover.jpg](close/dalian-flyover.jpg),
[close/fushe-flyover.jpg](close/fushe-flyover.jpg),
[close/karkand-flyover.jpg](close/karkand-flyover.jpg) and [close/reload.jpg](close/reload.jpg)
(the first load, the menu over the scene, after the disconnect, the second load before and after a
short flight, the quit dialog). Gaps still visible, all planned: no trees or undergrowth (M5), the
sea floor in place of water (M5), no fog (M6), and the M2 sky dome (M6). Dalian Plant's edge-west
view shows only sky, as it did in M2.11's Vulkan capture. Under PBR shading in linear space, the
scene is darker and greyer than M2's.

**The menu over the scene.** The in-game menu draws over the scene on all three maps and in the
reload run, before and after the reload. As in M2.11, it draws with its own opaque background.

**Frame times**, Release (`out/build/rend-vk-release`, validation off), each fly-over without
captures and with `exec game.lockFps 0`. The path is every phase from `spawn-screen` to the last
view (`frametimes.py --skip loading,loaded,menu,quit`); Dalian Plant's includes the new long shallow
view. Times in ms, p50 / p95 / p99 / max:

| Map          | Frames | Interval                  | CPU                       | GPU                     |
| ------------ | ------ | ------------------------- | ------------------------- | ----------------------- |
| M2.11 Dalian | 5,510  | 0.27 / 0.71 / 0.99 / 2.01 | 0.24 / - / - / 1.83       | 0.17 / - / - / 0.46     |
| Dalian Plant | 6,378  | 0.55 / 1.14 / 1.42 / 12.82 | 0.27 / 0.56 / 0.87 / 11.33 | 0.45 / 0.90 / 1.11 / 2.01 |
| FuShe Pass   | 3,562  | 0.66 / 1.14 / 1.32 / 12.55 | 0.44 / 0.73 / 1.18 / 10.04 | 0.56 / 0.84 / 0.88 / 1.61 |
| Karkand      | 3,440  | 0.71 / 1.17 / 1.46 / 12.43 | 0.38 / 0.50 / 0.88 / 11.38 | 0.61 / 0.87 / 1.12 / 1.74 |

No frame on any path is over 16.7 ms. The GPU time is about 2.5 times M2.11's at the median, from
the bundled and skinned meshes, the materials and the level of detail M3 draws; the scene pass is
at most 1.05 ms. The median CPU time is about where M2.11's was.

CPU parts (ms per frame, p50 / p99 / max). Two new timing items: `cpu:world`, the whole Vulkan world
half, and `cpu:gpu scene cull`, the culling pass's CPU side with the scene's uploads
(`Scene/BF2RenderWorld.inc`, `Scene/Scene.cpp`):

| Part              | Dalian Plant       | FuShe Pass         | Karkand            |
| ----------------- | ------------------ | ------------------ | ------------------ |
| world             | 0.09 / 0.34 / 11.67 | 0.12 / 0.40 / 11.03 | 0.12 / 0.26 / 11.01 |
| object drawer     | 0.01 / 0.13 / 10.77 | 0.04 / 0.16 / 10.02 | 0.05 / 0.12 / 0.27  |
| static mesh touch | 0.01 / 0.02 / 0.16 | 0.01 / 0.04 / 0.16 | 0.01 / 0.02 / 0.04 |
| gpu scene cull    | 0.01 / 0.06 / 10.74 | 0.02 / 0.08 / 0.35 | 0.02 / 0.04 / 10.84 |
| terrain walk      | 0.01 / 0.01 / 0.07 | 0.00 / 0.01 / 0.05 | 0.00 / 0.01 / 0.01 |

The visual updates and the particle update were measured with M3.7's counts file on a run before
its removal (same paths, otherwise the same code): at most 14 visual updates a frame, taking at
most 0.07 ms, and a particle update of at most 0.11 ms, on all three maps.

Each map has one or two frames of 10 to 12 ms, where M2.11's worst was 2.0:
- In the engine adapter (`object drawer`, about 10 ms), on Dalian Plant and FuShe Pass in
  `descend`, the frame where soldiers first come into view. The skinned meshes' normal-map
  conversions run on workers and finish in the next frames, and their materials are then rebuilt.
  What in the adapter takes the 10 ms was not narrowed down.
- In `gpu scene cull` (about 10.8 ms), on Dalian Plant and Karkand, once early in `pass`. On Karkand
  three of the scene's record buffers grew in that phase. On Dalian Plant none did, so growth alone
  does not explain it. A first allocation of new device memory (VMA, or the transient upload memory,
  which reaches 2 blocks in every run) would fit, but the renderer logs neither, so this is not
  confirmed.

Both happen once per run, and both are under the budget. They are recorded here for M6's frame
budget, not fixed in M3.

**Generated levels of detail** (M3.8's load-time cost). From the last `lod:` line of each load
(logged every 64 static templates, so the totals are a lower bound): Dalian Plant 328 meshes into
699 levels in 265 to 277 ms, FuShe Pass 243 meshes into 559 levels in 210 to 214 ms, Karkand 454 meshes into
1,007 levels in 416 to 421 ms, about 0.8 to 0.9 ms a mesh. The levels add 0.75 to 0.77 times the full
detail's indices. A load takes about 6 s from `loading` to `loaded` with a warm effect cache, so the
generation is 3 to 7 % of it, and the results stay uncached as M3.8 decided.

**Compact terrain.** M3.10's load line reported `compact 0` on every vanilla level that loads in
single player: the three close maps, and a load-only sweep of 16 more (Daqing Oilfields, Dragon
Valley, Great Wall, Gulf of Oman, Highway Tampa, Kubra Dam, Midnight Sun, Operation Clean Sweep,
Operation Harvest, Operation Road Rage, Operation Smoke Screen, Road to Jalalabad, Sharqi
Peninsula, Songhua Stalemate, Taraba Quarry, Zatar Wetlands). Kubra Dam then stops on the AI DLL's
assertion "There are no strategic areas defined!" (`AIMain.cpp:910`, `AI/AI.ai`), after the
terrain has loaded; that is outside the renderer. Mashtuur City, Operation Blue Pearl and Wake
Island 2007 have no single-player mode (`sp1/16` in `server.zip`), so the launcher cannot load them
and their flag was not read. M3.2 found their `terraindata.raw` to be version 26 like the others,
with sizes that give no sign of compact vertices. So no vanilla level that was checked is compact,
and the compact arm stays unported (decision 12).

**The D3D9 flavour** builds (`out/build/rend-d3d9-check`, `bf2_client`, `BF2_REND_VK` off) after
this task's changes.

**M3.7's counts removed.** `BF2_REND_DRAWER_COUNTS` and its `[TEMP]` code
(`RW-rendvk-drawer-counts`: `Geom/ObjectDrawerEngine.h/.cpp`, the calls in `Geom/ObjectDrawer.cpp`,
`Adapter/Drawer.cpp` and `RendDX9/BF2Render.cpp`'s particle update) are gone. The README's engine
adapter section keeps the result it gave.

Not checked: the MSVC gates and the Windows builds of the files this task changed
(`Geom/ObjectDrawer.cpp`, `Geom/ObjectDrawerEngine.cpp`, `RendDX9/BF2Render.cpp`), which are not
available on this machine; a vehicle being driven, or a soldier close up on FuShe Pass and Karkand;
the MEC and EU soldiers' normal maps (Karkand loads the MEC, whose conversions ran without errors,
but no MEC soldier was looked at closely); and maps with more than 16 players.
