# Vulkan renderer

OpenRefract's new renderer, developed on the `rend-vk` branch (named `rend-rewrite` until the fork;
the code and these notes still use that name as their milestone tag). It replaces the Direct3D 9
draw layer inside the renderer image with our own thin Vulkan layer and shaders written from
scratch in Slang. The goal is a modern client with a new look, not a reproduction of the retail
renderer.

It does not play alongside retail clients, so retail visual and visibility parity are not
constraints. The existing `RendDX9` renderer stays buildable as the reference until the owner
decides otherwise. The layering rule in [AGENTS.md](../../../AGENTS.md) applies: retail formats and
technique names live only in the import layer and the engine adapter.

## Boundary

Checked at source level in M0.1 (see its notes in
[progress/m0-foundations.md](progress/m0-foundations.md)).

**Kept, unchanged.** Everything the engine sees of the renderer image: the `initDll`/`deinitDll`
plugin entry, `IRenderer` and `IRenderView` (`RendMisc/`), the geometry interfaces
(`IGeometryTemplate`, `IParticleSystemManager`, `IMemeTexture`, `IDecalManager` and the rest),
`ISwiffRender` for menus and HUD, `IVideoOptions`, and the `renderer.*` console rows. No engine
code outside the renderer image names a D3D type, so this boundary holds. `ISwiffRender` is
already API-neutral and is implemented directly.

**Kept.** The `Renderer` object (`RendDX9/BF2Render.cpp`) as the holder of renderer state,
settings and console rows; geometry code reads its fields. Only its device side is replaced.

**Kept, draw half rewritten.** Each geometry renderer in `Geom/` and `GeomMisc/` keeps its CPU
half (loading, culling, LOD, light gathering, animation, particle simulation) and gets its draw
half rewritten. This was the approach of M1 and M2; from M3 on it is replaced by the target below. There is no single seam below them: the queued renderers (static, bundled and
skinned meshes, terrain, overgrowth) fill render queue entries that carry effect and D3D
pointers, and the rest (particles, decals, sky, roads, nametags, menu and font drawing, debug
drawers) issue their own draws. The queued ones move to a new queue and material system, the
immediate ones to a shared dynamic-geometry helper.

**Target, from M3 (decisions).** Three layers. The *retail import layer* is the geometry
renderers' load halves: it reads BF2's file formats and technique keys and produces native data,
and it is the only code that knows retail's meanings. The *native material system* holds
persistent PBR material instances (metal/roughness, linear) that new content can also use
directly. The *GPU scene* holds instances registered once, culled, LOD-selected and drawn from the
GPU; it replaces the per-frame draw halves (culling, LOD, light gathering and draw emission per
object). The terrain gets its own GPU-driven heightfield renderer (M4); the trees become persistent
scene instances, the undergrowth is scattered on the GPU, roads draw into a ground overlay, decals
are clustered and particles simulated in compute (M5); and point lights are clustered on the GPU
(M6). Game state, physics, animation and the engine-facing interfaces above are not
touched; the engine's bone matrices are uploaded, and the meshes skinned in the scene's vertex shader.

**Replaced.** The draw layer in `RendDX9/`: `DiceEffect`, `Effect`, `FXParameter`,
`ShaderManager`, `Ra/` (shaders and permutations), `StateManager`, `RenderQueues`,
`PostProductionFrameWork`, `BufferManager`, `TextureManager`, and the D3DX dependency. M6.14 to
M6.18 took them and the D3D9 stand-in out of the Vulkan flavour (PLAN.md): since M6.16 every texture
is the renderer's own (Code-made textures), since M6.17 a map load creates no D3D9 resource and
compiles no effect, and since M6.18 there is no D3D9 device at all, and the client links no D3D9,
D3DX or effect library and needs no DXVK (Where the code lives).

**Not touched.** The editor uses D3D9 directly and stays on `RendDX9`.

## Graphics layer

- Vulkan only for now. The baseline is Vulkan 1.3 with dynamic rendering, synchronization2,
  descriptor indexing (bindless) and timeline semaphores.
- No Vulkan types above the layer. The renderer uses our own handles (textures, buffers,
  pipelines, command lists) and our own format, state and barrier enums, so a D3D12
  implementation can be added later behind the same handles.
- Inside the layer, plain Vulkan: no abstract backend interface and no code written for a second
  backend until one exists.
- Memory through VMA, vendored and pinned in `Code/RendVk/External/vma/`.
- Compute and indirect draws (M3.9): compute pipelines share the graphics pipelines' layout and push
  constants; `dispatch`, `fill` and `copy` run outside a pass behind conservative memory barriers on
  both sides, so what one writes is visible to every later command; `drawIndexedIndirect` draws a
  count the GPU wrote. The device needs `drawIndirectCount` and `drawIndirectFirstInstance`.
- Storage textures (M4.2): a sampled 2D texture of one layer made with `TextureUsage::storage` gets
  one entry per mip in the table's storage binding (`RWTexture2D`, declared `WTexture2D` in
  `bindless.slang`, binding 6, an index space of its own; `Device::storageDescriptor`), written
  without a declared format (`shaderStorageImageWriteWithoutFormat`), through uniform indices only.
  It rests in the general layout, which sampling and storage writes both accept, so a dispatch can
  write one mip while draws sample the others; the dispatch's barriers order them. The device's
  start-up check writes one through a dispatch and reads it back. `r16Unorm` joined the formats.
- A compute module that writes buffers through the table declares binding 5 writable itself (a
  `RWByteAddressBuffer` array over the same descriptors, as `cull.slang` does). One that also imports
  `bindless` is listed in `BF2_REND_VK_WRITABLE_BUFFERS` (`RendVk.cmake`), which turns Slang's
  binding-overlap warning off for it alone; Vulkan allows the aliasing, which is of one descriptor
  type.
- Copies from GPU memory (M4.3): `copyToTexture` copies a buffer into one whole mip level and layer
  of a sampled texture, ordered like `copy`, for texels a compute pass wrote (texture composition
  below writes BC1 blocks this way). A 2D texture made with `TextureDesc::array` is sampled as a
  `Texture2DArray` even with one layer, for shaders that index a variable number of slices.
- Buffer uploads in call order (M6.19): copies in one upload batch are unordered, so a batch keeps
  the byte ranges it wrote to each buffer since its last copy-to-copy barrier, and an `upload` that
  overlaps one of them is preceded by a transfer barrier. Uploads to disjoint bytes, the common case,
  get none. Synchronization validation found the overlap in the glare records (M6.9), which upload
  their changes in `update` and again in `draw`.
- Dual-source blending (M5.11): `BlendFactor::src1Colour` and its kin name the fragment entry's second
  output of colour target 0 (`[[vk::location(0)]] [[vk::index(1)]]`), for a pipeline with one colour
  target; the device needs `dualSrcBlend`. The water multiplies the scene by it.
- Several targets (M6.4): the device needs `independentBlend`, since a pipeline's colour targets
  blend differently (the scene's colour, motion and mask). A colour target gets an sRGB view only
  when its description asks (`TextureDesc::srgbView`), since the view can cost a target its
  compression. A sampler made with `SamplerDesc::detailBias` adds the device's detail bias to its
  own; `Device::setDetailBias` waits for the GPU and replaces those samplers at their table indices.
- Shadow maps (M6.6): a depth attachment writes one layer of an array (`DepthAttachment::layer`); a
  pipeline takes a depth bias (`PipelineDesc::depthBias*`; the device needs `depthBiasClamp`); a
  sampler made with `SamplerDesc::compare` is a comparison sampler, read through the table's binding
  7, which holds every sampler again at the same index (`g_compareSamplers`), since Slang refuses two
  sampler types on one binding.
- Debug builds run with the validation layers on; the frame should stay validation-clean.

## Shaders

- Slang, compiled offline into a shader pack at build time. Pipelines are created while a level
  loads, never at first draw.
- Written from scratch. The retail `.fx` effects are not loaded; mods that ship their own effects
  will not render through this renderer.
- Content inputs stay: base colour, normal, detail, dirt and crack layers, the bundled meshes' gloss
  and GI maps, baked lightmaps, terrain hemi-maps, alpha. Retail techniques do not: environment maps,
  the SpecularLUT, the sky dome and retail's distance LODs are dropped (decisions). From M3 the
  retail import layer translates the inputs, with the
  technique keys mesh files carry, into native PBR material instances; no material record carries
  retail technique bits (decisions).

## Rules

**Layering (decisions, 2026-11-28).** This rule decides every design question on the branch:

- **Retail lives in one layer.** Retail file formats, technique names and bits, flags, structures
  and behaviour are known only to the retail layer. It has two parts: the import layer (the load
  halves, which turn retail content into native data) and the engine adapter (the calls the engine
  expects from the renderer image, such as the `ObjectDrawer`'s visual updates and transform push,
  and the geometry interfaces). Outside this layer no code names a retail type, field or technique,
  and none reproduces a retail quirk.
- **Native systems are new.** Materials, scene, culling, terrain, vegetation, particles and lighting
  are designed from scratch for current hardware: modular, data-driven, with their own data layouts.
  They are not modelled on retail and do not reuse retail systems (`RaShader`, `RenderQueue`, the
  drawer's sets and occluders, LOD tables, per-object light gathering). Their inputs are general
  concepts (base colour, normal, roughness and metalness, occlusion, a detail map, alpha cutout),
  not retail features.
- **No workarounds.** When retail data does not fit a native concept, the retail layer converts it:
  at load, or in a shader module that the retail layer owns. A native system never gets a field,
  flag or special case for retail content.
- **Room for better content.** Native systems take content better than retail ships (higher
  resolution, full PBR materials, new levels, more instances, longer draw distances) without any
  change to the retail layer.
- **The test:** would this still be here if retail content were removed? If so, it must not mention
  retail. If not, it belongs in the retail layer.

- Every milestone ends with a client that starts and shows its result. No half-switched renderer
  on the branch.
- Unported paths log and are skipped: one line per method, never silently. In the Vulkan build no
  D3D9 device exists, and none can be called: `D3D9Subset.h` declares no method of `IDirect3D9` or
  `IDirect3DDevice9` there, nor any D3DX function. A retail path that would still work through D3D9
  logs once and refuses.
- The new look is worked on once a map draws (M2), not before.

## Building and running

The new renderer is a flavour of the Linux client's renderer image, selected with the CMake
option `BF2_REND_VK` (needs `BF2_LINUX_CLIENT`, so the `linux-client` preset). With the option
off, the build is exactly the D3D9 renderer. Use a separate build directory for each flavour:

```sh
cmake --preset linux-client -B out/build/rend-vk -DBF2_REND_VK=ON \
    -DBF2_SLANG_ROOT=$HOME/games/openbf2/deps/slang-2026.22.1
cmake --build out/build/rend-vk --target bf2_client -j 12
```

The build needs the Vulkan headers and loader (1.3 or newer), libpng, libjpeg and Slang's `slangc`
at exactly the pinned version, 2026.22.1; not DXVK, the native effect dependencies (vkd3d-shader,
MojoShader) or their checks, which belong to the D3D9 flavour. Use the official release tarball
`slang-2026.22.1-linux-x86_64.tar.gz` from github.com/shader-slang/slang (SHA-256
`37156099ebaabf62cd92522eba55eb93b8663e65ea3be618ce015d9a8edda6bc`), extracted to a directory
that `BF2_SLANG_ROOT` names. Configure stops if `slangc` is missing or reports another version.

Shaders are compiled at build time. Each `Code/RendVk/Shaders/*.slang` listed in
`BF2_REND_VK_SHADERS` (`RendVk.cmake`) becomes one SPIR-V module, and the modules are packed into
`bin_linux/rendvk/shaders.pak` beside the client binary. Modules without entry points, such as
`bindless.slang` (the bindless table every shader imports), are not listed; they are found through
the include path and rebuild their importers through the depfile, and so are headers shared with C++
(`Material/Blocks.h`, found through `-I Code/RendVk`). The device loads the pack when it is
created and builds its pipelines then. `BF2_REND_VK_SHADER_PACK=<path>` loads another pack. If the
pack is missing or malformed, device creation fails with a log line and the client does not
start. A client built this way logs
`[rend-vk] renderer flavour: ...` to stderr and the renderer log when the renderer image starts.

The Vulkan validation layers (`vulkan-validation-layers`) are on in every build type except
Release and MinSizeRel; `BF2_REND_VK_VALIDATION=0` or `1` overrides that at run time, and `sync`
turns them on with synchronization validation as well (slow; M5.2). Validation
messages go to stderr as `[rend-vk] validation ...`, and the device logs their count when it is
destroyed. The device is destroyed only when the game quits through the menu's Quit button: the
window's close button, and the launcher's `--seconds` limit, end the process before the
renderer shuts down.

### Debug freecam

F8 in a loaded level turns on a free-flying camera that starts at the current view; F8 again
returns to the player's view. Mouse to look, W/A/S/D to move, Space or E up, Ctrl or Q down,
Shift five times faster, Alt five times slower, and the wheel scales the base speed (20 m/s to
start; each change is logged as `[freecam] speed`). The HUD is hidden while it is on
(`renderer.drawHud 0`; the row's earlier value comes back when it goes off). It works with both
renderer flavours.

The camera is client-only (`Platform/DebugCamera.h`): `BF2Render::render` draws from it in
place of the player's view, after the input script's camera, which takes precedence. The player,
the server and the game state do not move, so sound stays at the player and the server only
updates objects near the player. While it is on, the SDL host keeps the mouse, its buttons and
the camera's keys from the game, releasing any of them the game held when it turned on; other
keys still reach the game. F8 itself never does, so seat 8 has no key. The camera keeps the mouse
captured, so turn it off before using the in-game menu. Unloading the level turns it off.

### Script runs

`tools/rendvk/run.py` runs the input scripts below and gives one verdict per run. It builds
`bf2_client` first, runs each named script in turn through `tools/linux/client.py` with a warm
cache (below), and watches the log itself. It stops a run at once when the script cannot be read, has a
parse error or times out. It also stops a run whose log goes silent for 90 s, or whose client is
still running 30 s after the script's last step. Each script's `#@` header names its map, its
extra environment, its suites and the log lines it expects. Every run must also have no
`[FRONTIER]` line, abort trace or segmentation fault, exit code 0, and 0 validation errors. The
report gives each run's load times, phases, presents and validation count, plus a contact sheet of
its captures. It also scores each capture against the script's baseline (`--baseline` saves one)
and makes a side-by-side sheet of the captures that differ. The client runs at 1920x1080 (since
M6.2; before it 1280x800), the size the scripts' menu and HUD positions are written for; `--width`
and `--height` change it for runs without clicks.

**Suites.** `--suite NAME` runs every script whose `#@ suite` line names it:

| Suite | Scripts | What it is for |
|---|---|---|
| `quick` | `dalian` | The regression check after a renderer change, in one launch: Dalian Plant's held views, the grass, roads, impostors, trees and anti-aliasing views and settings, a map reload, then a spawn on the reloaded map with the weapons, the HUD's screens, the soldiers, the scene's zoom and out-of-view checks, decals and effects. |
| `maps` | `fushe`, `karkand`, `dragon` | The other three maps' held views, when a change can differ per map. |
| `features` | one script per feature (grass, trees, reload, decals, ...) | Run the one script of the feature being changed while working on it, not the whole suite. |
| `timing` | the four fly-overs and `firefight` | Frame-time runs, with `--timing`. Not a regression check. |
| `census` | `session` | The M6.1 session of what a player reaches on foot, its fight in real time under `--soak`. |

The regression scripts hold views: each capture is a camera jump held 60 frames, so a capture
compares with its baseline from the same pose every time and the run is short. `dalian`, `fushe`,
`karkand` and `dragon` hold every capture pose of their map's fly-over (and the M5.11 water views);
the fly-overs keep their camera paths for frame times.

A feature's body lives in `tools/rendvk/inc/feature/NAME.txt` with its `#@ expect` lines; its own
script is the join, the body and the quit, and `dalian` runs the same body in the shared launch.
A body leaves the console settings it changes as it found them, and states the view it starts
from and ends with (the spawned bodies steer by relative mouse moves). The scripts with test
scenes (`foliage`, `particles`, `water-particles`), the time running (`water-motion`) or no map
(`menu-walk`) keep launches of their own.

A task runs the scripts its done condition names, or the one script that shows the change, and
nothing more. `--suite quick` and the other suites run only when the owner asks for them.

**Fast by default.** run.py expands the script before the client reads it (the expanded copy is
`<session>/<script>.script.txt`):

- `include NAME` inserts `tools/rendvk/inc/NAME.txt`. `join` goes from the map load to the world
  behind the spawn screen, `spawn` spawns a Special Forces soldier at Construction Site, and `quit`
  quits through the in-game menu so the device logs its validation count. They wait on log lines
  where the game prints one (the level's environment capture, BF2_PLAY_TRACE's first living-player
  line), and keep short fixed waits only for menu screens that print nothing. An include may carry
  `#@` lines (`spawn` sets `BF2_PLAY_TRACE=1` and fails the run when the spawn never comes).
- `unlock-fps` (in `join`) turns the 100 fps cap off with `exec game.lockFps 0`. The `fly` steps
  and `wait-frames` count frames, so the camera paths draw the same views in the same frames, only
  sooner. A `#@ realtime` script (`session`, whose bots fight for a set time) keeps the cap under
  `--soak`.
- `soak-ms N` is a long wait that only `--soak` and `--timing` keep: the decals' and effects' fights,
  and the firefight's last two minutes. Without them the run checks the same views and skips the
  waiting.
- `--timing` sets `BF2_REND_VK_TIMING`, drops the `capture` lines (each costs about 90 ms in its
  frame) and summarises the run with `frametimes.py`.

```sh
tools/rendvk/run.py --list
tools/rendvk/run.py --suite quick
tools/rendvk/run.py grass                      # one feature
tools/rendvk/run.py --env BF2_REND_VK_HEIGHTFIELD_CHECK=1 --show 'terrain maps|heightfield: check' reload
tools/rendvk/run.py --timing --suite timing    # BF2_REND_VK_TIMING, summarised by frametimes.py
tools/rendvk/run.py --soak decals              # the full three-minute fight
```

Runs, the warm cache, the profile state (copied once) and the baselines live under
`$BF2_AGENT_DIR` (default `~/games/openbf2/agent`). Since M6.18 the Vulkan build compiles no
effects, so the warm cache is the GPU driver's pipeline cache (`XDG_CACHE_HOME`); without it a start
takes about 13 s longer. `--cold` uses a fresh cache, for runs that measure the driver's pipeline
compiles. Only one run goes at a time, and none starts while another
`bf2_client` runs. The exit status is 0 only when every run passed.

### Content census

Three scripts survey the vanilla content as the game reads it, without running it:
`tools/rendvk/terrain_census.py` (M4.1: the heightmap cluster, `terraindata.raw` and the patches'
maps), `tools/rendvk/world_census.py` (M5.1: the placed trees and their templates, the
undergrowth, the compiled roads, the water, and the particle and decal templates) and
`tools/rendvk/finish_census.py` (M6.1: each level's sun, fog, draw range, flare and lightmaps, the
placed lights and glows, the light-source templates and the bundled meshes' additive glows). Each
takes the mod directory and prints a report; `--json` keeps everything, `--level` limits the levels,
and `world_census.py --overdraw LEVEL` also rasterises grass and tree views with the textures' alpha to
count the fragments a cut-out surface shades. `tools/rendvk/firefight.txt` is the run for live
effect counts: Dalian Plant with bots, the player spawned, five minutes of a camera over the plant.
`tools/rendvk/session.txt` (M6.1) goes through what a player reaches on foot with the HUD on (the
spawn screen, the map, the scoreboard, the squad screen, the commo rose, a zoom, fire, under the sea,
a fight).

```sh
tools/rendvk/world_census.py ~/games/openbf2/bf2/mods/bf2 --overdraw Dalian_plant --json world.json
```

### Fly-over and frame timing

`tools/rendvk/flyover.txt` flies a scripted camera over Dalian Plant: from the spawn screen with
the HUD off, over the plant, out to sea, an overview, the four map edges looking out at the
surrounding terrain, a still view and a full turn at ground level, and (since M3.13) a long
shallow view across the plant, with a capture at each held view; it ends with QUIT and YES from the
in-game menu, so the device is destroyed and logs its validation count. `fushe-flyover.txt` (FuShe
Pass: clouds and hills) and `karkand-flyover.txt` (Strike at Karkand: a town on a 513 grid with a
140 m view distance) fly the same kind of path on the other two maps M3.13 checks, and since M6.2
`dragon-flyover.txt` on Dragon Valley, M6's heavy map (the densest statics and trees), each with a long
shallow view that reaches statics fading at their cull distance (the transparent bucket). Since
M4.7 all three also walk at eye height (1.8 m over the heightmap cluster's heights) along a steep
hillside, turn fully on it, and walk along roads, for the terrain's full-resolution near field;
the steps were generated from the cluster's heights, sampled every 4 m and merged where the
ground is straight. A `capture` is taken at the next present, so a script that moves the camera
with `camera` right after one waits a frame or two first. The camera is the input script's (`camera`, `fly`, `camera-fov`;
[docs/macos-c-input-script.md](../../heritage/macos-c-input-script.md)). It lives in the engine, not the
renderer: `BF2Render::render` (`Game/Main/BF2Render.cpp`) sets the script's pose through
`IRenderView::setViewMatrix`, so both flavours fly the same path, and every `fly` step moves once
per pump, so a run draws the same views in the same frames whatever the frame rate. The render
view builds its culling frustum, the terrain's camera position and the shader camera constants
from that matrix. The script's `phase` lines name the frames.

`BF2_REND_VK_TIMING=<file>` makes the graphics layer write one line per presented frame
(`Gfx/Timing.h`): the interval from the last present, the CPU time (the interval less the time
blocked in the device: the frame slot's wait, image acquisition and the present), the GPU time of
the frame's commands and of each pass by name, from timestamp queries (and of spans inside a pass,
`CommandList::beginTiming`, written like passes: since M4.7 `ground draw`, inside `scene`), the script's phase, and
the CPU time of parts the renderer times itself (`Device::addCpuTime`, written as `cpu:<name>`:
`world`, the whole Vulkan world half, and within it `object drawer` (the engine adapter's
deferred pass, with the `static mesh touch` inside it), `ground draw` and `gpu scene cull` (the
culling pass's CPU side with the scene's uploads)). `tools/rendvk/frametimes.py <file>` prints the median, 95th and 99th
percentiles and maximum per phase and for the run, the frames over 16.7 ms, the worst frames with
their passes, and the CPU parts per phase; `--skip`
leaves phases such as `loading` out of the run totals. The present mode follows `renderer.vsync`
(the display mode's vsync flag); with it on, the interval cannot drop below the display's refresh,
so CPU and GPU times are the measures to read. The game also holds itself to 100 fps unless the
script runs `exec game.lockFps 0`.

```sh
tools/rendvk/run.py --timing flyover
tools/rendvk/frametimes.py <session>/flyover-timing.txt --skip loading,loaded
```

The scripts use run.py's `include`, `unlock-fps` and `soak-ms`, which the client does not read, so
they run through run.py; its expanded copy in the session directory can be handed to
`tools/linux/client.py` as `BF2_INPUT_SCRIPT` (an absolute path: the client runs in the content
directory). Captures cost about 90 ms in their frame, so `--timing` leaves them out; every run
already has the frame cap off. `tools/rendvk/spawn.txt` spawns a Special Forces soldier on Dalian Plant through the spawn screen (kit, a press on the map, DONE), with captures of the first-person rifle and pistol with the HUD off, and quits through the menu; the spawn point inside the group is random. `tools/rendvk/soldiers.txt` (M3.12) spawns the same way, then turns twice through eight captures, right after the spawn and 15 s later, to catch teammate bots in third person. `tools/rendvk/foliage.txt` (M5.4) holds the material spheres' scene (`BF2_REND_VK_SPHERES=1`) with its test plants over Dalian Plant from four headings, twice half a second apart for the wind, and at 120 degrees of field of view, and expects the material, light and coverage checks' lines. `tools/rendvk/trees.txt` (M5.5) views Dalian Plant's birch and pine stands from inside, from above and from 300 m and 600 m away, captures the sway half a second apart, culls the far stand with `Overgrowth.viewDistance 150` and hides every tree with `renderer.drawOvergrowth 0`, with the tree check on (Trees below). The fly-overs hold the wind's time (`BF2_REND_VK_WIND_TIME=100`) so their swaying trees repeat between runs. `tools/rendvk/reload.txt` checks a map unload and reload: it
holds a view, opens the in-game menu over the scene, disconnects, starts the selected single-player
map again, holds the same view and quits through the menu, so the device is destroyed and logs its
validation count.

### Textures

Since M2.5 a texture `TextureManager` loads from a file goes straight to the GPU: the Vulkan
`loadTextureFromFile` (`Code/RendVk/Texture/TextureManagerLoad.inc`) finds, watches and mip-skips
the file as the D3D9 one does, reads the DDS file itself (no D3DX) and puts the image into a
`gfx::Texture` that the `EngineTexture` holds (`gpuTexture`); it has no D3D9 texture and no CPU
copy. Draw halves take a texture from its `EngineTexture` through `texture::of`
(`Texture/Texture.h`), which also covers the code-made ones (Code-made textures below). A lock of
such a texture (the HUD minimap's combat area) reads the level back from the GPU and uploads it
again at unlock. A load into the system-memory pool, which D3D9 makes a CPU texture for copying
from (the font's `_sys` pages, the name tags' rank icons), puts the kept levels into the texture's
CPU image (`cpuImage`) instead, in the file's D3D9 format. A file that is not a DDS file, or whose
format has no GPU format, is logged (`[rend-vk] texture ... not loaded`) and left without an image.

Since M3.5 the 16-bit colour formats (R5G6B5, A1R5G5B5, X1R5G5B5, A4R4G4B4, X4R4G4B4) are stored
expanded to BGRA8 (`texture::loadFormat`, `expand16` in `Texture/Formats.h`), since they have no
sRGB form and the material system reads colour textures through sRGB views. The texture keeps the
file's D3D9 format; a lock packs the level back into it and the unlock widens it again. Every image
a texture gets counts (`texture::images`): textures usually get their images after the templates
that name them have loaded, and a reload replaces an image in place, so holders of bindless indices
(the imported material instances) rebuild when the count changes.

**Coverage-preserving mips** (`Texture/Coverage.{h,cpp}`, `Shaders/coverage.slang`, M5.4). A
cut-out material queues its base colour texture with its cutoff (`coverage::preserve`; the foliage
surface does, the standard surface not yet). Before the next scene pass the texture's mips are
copied into a buffer as stored, each mip's alpha counted into a histogram, and each mip below the
top scaled by cutoff / a_m, a_m the alpha above which the top level's share of its texels lies (or
the next bin up where that comes closer), clamped to 1; BC3 alpha blocks are re-encoded (endpoints
the largest and smallest value, eight-value mode), BC2 alpha quantised again and the alpha byte of
8-bit RGBA and BGRA replaced, colour kept bit for bit, and the mips copied back. BC1 and other
formats are left as they are and logged. A texture is done once per image, the first cutoff
winning; at most 32 textures a frame. At start-up a check rewrites a soft-blob texture stored as
BC3 and RGBA8, reads it back and decodes it, and aborts the client unless each mip of 256 texels
or more covers the top level's share within 0.03 with colour kept; it logs `[rend-vk] coverage:
check: BC3 and RGBA8 mips keep the top level's coverage at 0.50 (up to ... lost without the step),
colour kept`. `Device::describe` gives a texture's description for it.

**Texture composition** (`Texture/Compose.{h,cpp}`, `Shaders/compose.slang`, M4.3) makes a BC1
texture on the GPU from a grid of source textures, for maps that content ships in pieces. Each
square cell takes its own sources, any size and format, turned by a quarter turn or mirrored if the
cell says so. A source as fine as the output is read texel for texel, from its own mip of the same
density where it has one, else as the mean of its texels under each output texel; a coarser one is
filtered bilinearly. Every mip level is encoded block by block (the bounding box of the block's
colours along the diagonal their covariance points along, four-colour mode, each texel the nearest
of the palette) into a buffer and copied in. The mips stop where a cell is one 4x4 block, so no
level mixes two cells. Two kinds: colour (red, green and blue as stored: sRGB values stay sRGB, and
the texture gets an sRGB view), and weights (up to 8 layers, each a channel of one of the cell's two
sources, zeroed outside the cell's layer mask and normalised to sum to 1; layer i is channel i % 3
of slice i / 3 of a 2D array). The texture is made at once and filled before the next scene pass
(`compose::update`, from `scene::begin`), in the order it was asked for, so one composed texture can
be a source of the next. Composition re-encodes BC1 sources: a decoded block's colours lie on a line,
so its endpoints mostly come back, but the result is not bit-exact. At start-up a check composes known
cells (each orientation, an absent cell, a box-filtered mip, masked and normalised weights), reads
them back, decodes the blocks and aborts the client on a difference; it logs `[rend-vk] compose:
check: orientations, absent cells, box mips and masked, normalised weights read back as expected`.

### Mesh geometry

Since M2.6 a static mesh template's geometry goes straight into the geometry pool when the
template loads: the Vulkan `buildVertexBuffers` and `buildIndexBuffer`
(`Code/RendVk/Mesh/StaticMeshBuffers.inc`) are the D3D9 bodies with only their buffers replaced, so
the template's CPU fields (compression scales, vegetation normals and copies) come out the same and
each stream holds the bytes the D3D9 body writes, except the tangent stream since M3.5: it holds
the first tangent and its handedness as `short4n`, w the sign s for which s times
cross(normal, tangent) is the bitangent, taken from the flip byte the file stores in each vertex
(retail's shader builds the binormal as cross(tangent, normal) times (1 - 2w), from the compressed
position's w; uncompressed vertices read w as 1 there, here the file's byte for both). The streams (base, extra texture coordinates,
tangents) lie one after another in one pool range and the 16-bit indices in another; the
template's `m_gpuGeometry` (`Mesh/Mesh.h`) holds them with each stream's offset, stride and
elements (usage, set and `VertexElement` type), and they go back to the pool when the template is
destroyed. The record is the same for every mesh type; bundled meshes fill it since M3.11 and
skinned meshes since M3.12 (below). The template has no
D3D9 buffers: `m_vertexStream`, `m_uvStreams`, `m_tangentStream` and `m_indexBuffer` stay null, so
the D3D9 draw paths that test them (`drawShadowMap`, the expansion pack's draw) return early; the
Vulkan `drawVanilla` tests `m_gpuGeometry` instead (GPU scene below). Each load logs a `StaticMesh:` line in the renderer log
with the running totals and the pool's state.

Since M3.11 a bundled template's geometry goes into the pool in a layout of the renderer's own, not
the D3D9 body's compressed buffer (`Mesh/BundledMeshBuffers.inc`, `Import/BundledMesh.cpp`): one
stream of position float3, normal and tangent `short4n` (w the bitangent's sign, `2 flip - 1` from
the third byte of the file's blend indices, as for statics), texture coordinates float2 and the
vertex's part as its joint index (`ubyte4`), 40 bytes; the six meshes with animated texture
coordinates add their second set and the texture transform index (the blend indices' fourth byte),
52 bytes. 500 of vanilla's 506 bundled files share one float layout (48 bytes) and the other six
add the second set (56). The template's compression scales stay the identity, so
`decompressPosition` answers the file's positions. Each load logs a `BundledMesh:` line.

Since M3.12 a skinned template's geometry goes into the pool likewise (`Mesh/SkinnedMeshBuffers.inc`,
`Import/SkinnedMesh.cpp`), in place of `MeshTemplate`'s D3D9 buffer build: one stream of position
float3, normal and tangent `short4n` (the sign from the blend indices' third byte, as for bundled
meshes), texture coordinates float2, two joint indices (`ubyte4`, 255 for none) and their two weights
(`ubyte4n`, the file's weight and one minus it), 44 bytes. Every vanilla skinned file has the same
52-byte float layout: one weight and two palette indices per vertex. The indices are remapped at
import (Skinned meshes below). Each load logs a `SkinnedMesh:` line.

### GPU scene

Since M3.6 static meshes are drawn from a persistent GPU scene (`Code/RendVk/GpuScene/GpuScene.h`),
which replaced M2.7's per-frame queue. The scene holds meshes and instances in GPU buffers for as
long as the content lives, each table with a CPU copy whose changed records are uploaded in runs
before the frame's first draw (a table that outgrows its buffer moves into one twice the size):

- a **mesh** is a `mesh::Geometry` in the pool, its parts (a triangle-list range and a material
  instance each) and its variants (the parts drawn together with their local bounds: an authored
  form), each with an optional chain of coarser levels (since M3.8, below);
- an **instance** is a mesh placed in the world: its variant, its world transform and the one before
  it (for motion vectors, M6), its opacity and its baked inputs.
- since M5.4 a geometry may carry the `foliage` attribute (`mesh::Usage::foliage`): per vertex the
  wind's bend and flutter weights, in metres per unit of the wind's strength (0 at a plant's root),
  and an occlusion. `meshVertex` bends such a vertex by the frame's wind (Lighting below, Wind) and hands the
  occlusion on as `MeshVertex.occlusion`, 1 for a geometry without it; the mesh record is 272 bytes. The baked inputs are a texture over
  the instance's surface on a texture coordinate set and atlas transform of its own, with a channel
  each for ambient occlusion (multiplying the material's), the sun's visibility (scaling the sun) and
  baked diffuse light (times a colour in lux, added as a Lambert term).

Setters compare with what the scene holds, so the retail layer hands over its current values every
frame and only real changes travel. A transform set in a frame makes the one held before it the
previous transform; an instance that did not move has its previous transform caught up the frame
after. Until M5.2 each frame the instances to draw were touched (the live list); since M5.2 an
instance draws from the moment it is added until it is hidden or removed (GPU-resident, below).
The culling pass runs before the scene pass opens (since M3.9; `scene::begin` calls
`gpuscene::cull`, so the world half runs the engine adapter's walk before it opens the scene):

- **Opaque draws are culled and written on the GPU.** Each part's material and the mesh's index
  buffer put the part in a *bin*: the draws that share a pipeline and an index buffer. The CPU sums,
  for each bin, the most parts each live instance's variant can draw there (its own parts or any
  level's) and lays the bins' runs out one after another. `Shaders/cull.slang` then runs one thread
  per live instance: it tests the variant's box, placed in the world, against the view's six
  planes, picks the level (below), and appends one indexed indirect draw and one 8-byte draw record
  (instance, part) per part to the part's bin, whose word in the count buffer counts them. The
  world half draws each bin with one indirect count draw (`CommandList::drawIndexedIndirect`),
  bins ordered by pipeline; the draws inside a bin are in the order the threads wrote them. A
  draw's first instance is its record's index.
- **Transparent draws stayed on the CPU until M5.2** (an instance whose opacity is below 1, and a
  blended material's parts): the same box test, the same level choice, sorted back to front, written
  as draw records into transient memory and drawn one by one. M5.2 sorts them on the GPU (below).
 Every model's scene entry reads the records through `Shaders/meshscene.slang` (the draw,
part, instance and mesh records, the vertex pulled through the bindless table and placed in the
world, the baked inputs, and the lit, premultiplied result `meshShade` with `shade()` from Lighting
below); the standard surface's entry is `Shaders/standardscene.slang`, registered by
`gpuscene::prepare`. The world half draws the opaque bucket where retail flushes its world queues
and the transparent bucket where it flushes its transparency queue. Until M5.2 the engine's walk
decided which instances were live (its distance cull and fade, and the object flags only it sees)
and the culling pass only removed those outside the view. Occlusion culling is M7 (decisions).

**GPU-resident (M5.2).** The CPU hands the scene changes only (decision 10 of M5):
- *Changes come from the objects* (`Adapter/SceneWalk.cpp`). At the end of the adapter's deferred
  pass the walk visits every object the object manager holds in its grids (one sphere query per
  grid around the whole map), down their trees, and hands each geometry over through its type's
  sync (`staticMeshSync`, `bundledMeshSync`, `skinnedMeshSync`, beside each type's draw); setters
  compare, so only changes travel. An object is drawn while it and every object above it are
  enabled and visible; an instance no sync showed this frame is hidden. Objects the engine's frustum
  walk did not visit get the transform push that walk would have made, without the decal call. The
  engine does not animate soldiers it does not draw: their joints and transforms stay as last drawn
  while out of view, and are current again the frame they come back, since the walk runs before the
  culling pass (`tools/rendvk/scene-views.txt`). M6's shadow views will see them as last drawn.
  Since M5.3 the walk syncs only the trees that can change each frame: those holding an object of
  the object manager's update lists, those the engine's frustum walk visited (its draw updates
  their state, such as a bundled mesh's height over the ground), and, the next frame, those that
  were dynamic or whose sync changed the scene (`gpuscene::changeCount`; parked vehicles move
  parts outside the update lists). A sweep re-syncs every other root once every 32 frames (the
  roots by object id in 32 buckets, refreshed from the grids each pass; new roots are synced at the
  refresh), which bounds how late a change made from outside shows. Each instance keeps the verdict
  of the last sync that reached it; a root that leaves the registry has its instances hidden at
  once. An object's geometries are synced after the objects below it, whose matrices a vehicle's
  parts read. `BF2_REND_VK_WALK_CHECK=1` runs the full walk after the split one as a dry run of the
  scene (`gpuscene::beginDryRun`) and logs each object whose hand-over would differ for longer than
  the sweep's delay.
- *Culling by projected size* (`gpuscene::Cull`): each instance carries a radius, a cull size, a
  keep distance and a fade band; each view gives its zoom and its range. Retail's distance cull is
  converted into it per object (`SceneWalk.cpp`), and the fade is a stateless dither around the
  threshold. Since M6.11 an instance may instead be culled by its radius on screen in the camera's
  pixels (`Cull::byPixels`, below `gpuscene::setMinPixels`, 2 by default,
  `BF2_REND_VK_CULL_PIXELS` to tune), so it draws to the range once it is a few pixels across.
  The walk gives that to static and bundled meshes; soldiers, vehicles, what hangs below them and
  skinned meshes keep retail's cull, since the engine updates only what its own walk visits.
- *Bins with an upper bound*: each bin's space is the most draws its instances (and streams) can
  write there in a frame, kept with the scene's changes and laid out when a bin outgrows its space;
  the culling pass fills it with atomics, so the CPU does no per-frame work for it and no draw is
  dropped. A part's bin is chosen when the mesh is binned, not per frame.
- *One sort for blended draws*: the culling pass writes blended parts (and every part of an instance
  below full opacity) as draw records with a depth key into one list, `Shaders/sort.slang` sorts it
  back to front on the GPU (a radix sort, four 8-bit passes over the keys) and writes one draw
  each, and the one blended pipeline (`Shaders/blended.slang`) draws them with one indirect draw,
  picking the material model per draw through the function its model registered
  (`gpuscene::addBlendedModel`, `BF2_REND_VK_BLENDED_MODELS`, a switch generated into
  `blendedmodels.slang`): premultiplied, depth tested, not written.
- *Views*: the culling pass writes each view's outputs (draws, counts, blended list) into its own
  block; the camera is the only view until M6's shadow cascades join.
- *The cut-out prepass*: a bin whose material cuts out draws twice, first its depth alone with the
  alpha test and the dither (`Scene.h`, `kCutoutDepthPass`, the models' `psDepth`), then shaded
  with the depth tested equal and nothing discarded (`kCutoutShadePass`, `psShade`); every other
  opaque bin is shaded after that depth too. Material passes can turn colour or depth writes off
  (`material::PassDesc`).
- *Transient instance streams* (`gpuscene::addStream`): a run of the instance table that a producer
  on the GPU writes each frame (`Shaders/streamrecord.slang`), with a count; culled, levelled,
  binned and shaded as registered instances, by a culling dispatch of their own. A stream reserves
  its capacity, which its bins count as that many instances (since M5.6 of whichever variant it
  lists puts the most parts in each bin). The scatter (M5.6, Scatter below) is the first producer;
  M5.2's test producer (`BF2_REND_VK_TEST_STREAM`) went with it. `BF2_REND_VK_CULL_IGNORE_ZOOM=1` culls as if
  unmagnified, for checking that a zoomed view draws further (until M5.14).
- *Visibility bits and world decals (M5.8)*: the culling pass sets a bit per row it draws, after
  its statistics in the count buffer, read back with them (`gpuscene::wasVisible`, up to three frames
  old); an instance added with `worldDecals` takes world decals (Decals below), and `tables()` hands a
  GPU pass the instance and data tables.
- *Quad draws (M5.9)*: one producer on the GPU, the particles (Particles below), appends its own
  records and keys to the blended list during the culling pass (`setQuadWriter`), a record whose
  first word has `kQuadRecord` set. The sort's draw pass makes a run of them one draw of up to
  `kQuadRun` quads, its first instance its sorted place with that bit, and `blended.slang` draws
  such a draw through the particles' path (`MeshPush::blendedValues` names the sorted values).
  The writer also fills a second list for the overlay, sorted and drawn in the overlay bucket after
  its parts.
- *Water bins (M5.11)*: a part whose material's model has an entry for the water pass is culled,
  levelled and binned like an opaque part, but its bin (`Bin::water`, with the shading pipeline and the
  depth stamp's in place of a prepass) is left out of the opaque bucket and drawn only by the water
  pass, `Bucket::water` and `Bucket::waterDepth` from the camera's draws of the frame
  (`gpuscene::drawsWater` says whether any has instances).
The timing file's counts add `gpuscene prepass bins`, `gpuscene stream rows`, the blended draws and
the dropped blended draws (past the list's capacity), and the walk's `scene walk roots` (synced
this frame), `objects`, `geometries`, `shown`, `pushes` and `records` (roots known), with the check
mode's `scene walk check differs` and `longest` (frames).

**Levels of detail (M3.8).** A variant may carry a chain of coarser levels, each a set of parts and
its error: the largest distance of its surface from the variant's, in the mesh's units. Each frame
an instance draws the coarsest level whose error, scaled by the instance's largest axis and
projected at the distance of the variant's bounding sphere (the near plane at least), stays below
one pixel of the swapchain's height; a variant without levels draws as it is. The culling pass
makes this choice for opaque instances, the CPU the same one for transparent ones. The chains are made at
import by `Code/RendVk/Lod/` with meshoptimizer's simplifier (vendored, `External/meshoptimizer/`):
each part is simplified on its own with the vertices it shares with another part locked, so parts
and materials that meet keep meeting, and small disconnected pieces are pruned once the error
allows; levels aim at half the triangles of the one before, and the chain ends after six
levels, when a level keeps more than 85% of the one before, or below eight triangles. Each level
starts from the one before and adds its error, and its indices are ordered for the vertex cache.
Simplification only removes vertices, so every level draws LOD 0's vertices with all their
attributes and reads its lightmap.

**More geometries, card thinning and impostors (M5.12).** A mesh may have geometries besides its own
(`MeshDesc::extraGeometries`; each part names one, `Part::geometry`), each described in a row of the
scene's mesh table that no mesh holds, so a level can draw vertices its full detail does not have;
the culling pass reads each part's index base from its own geometry's row. Two kinds of levels use
them (M5 decision 4):
- *Thinned cards* (`lod::thinCards`): for cut-out leaf cards, which simplification melts into blobs,
  a level keeps a share of the cards whole (3/4 of the level before's, chosen by a hash of each
  card's first triangle, so each level keeps a subset of the one before) and scales each kept card
  about its centre by the square root of the area lost, so the crown keeps its density. A card is a
  connected piece of its part; a part with fewer than 16 cards is simplified instead. The kept cards
  are copies of the source vertices with scaled positions (`mesh::derive`: every stream copied, the
  position re-quantised with a scale of its own), in a geometry of their own. A level's error is the
  median card's radius times the growth (the scale less 1): the distance a kept card's corner moved.
- *Impostors* (`Impostor/Impostor.h`): the chain's last level, one quad over the variant's bounding
  sphere drawn by the impostor model (below). Its error is the sphere's radius over 24, so it draws
  once the sphere's radius projects below 24 pixels, about its atlas's resolution. A level whose
  error is not below the impostor's would hide it (the scene walks the chain while errors fit), so the
  import drops such levels.

**Joints, texture transforms, world bounds, layers and visibility (M3.11).**
- A geometry with joint indices is *jointed*: each vertex is placed by up to four of its
  instance's joints, weighted by its joint weights (its first joint alone without them), instead of
  by the instance's transform. Joints are affine transforms in world space that the owner sets
  every frame (`setJoints`); each keeps the one before it, as transforms do, and an instance that
  moved catches its previous values up the frame after. Joints and texture transforms live in the
  scene's instance data table, a run of 16-byte rows per instance (six per joint, two per texture
  transform), uploaded in runs like the other tables.
- *Texture transforms* (`setTextureTransforms`) are affine 2 by 3 transforms of texture
  coordinates. A material that animates its coordinates reads set A plus set B through the transform
  the vertex's texture transform index names (`meshAnimatedTexcoord`): a pivot and an offset, so a
  wheel's face turns about its own centre and a track scrolls.
- *World bounds* (`setWorldBounds`): an instance whose surface moves on its own hands the scene a
  box in world space, which culling and the level of detail use in place of its variant's box placed
  by its transform. The level's distance is now measured to the bounding sphere of the box in the
  world for every instance, on the GPU and the CPU alike.
- *Layers* (`Layer`): world instances are culled and drawn with the scene's camera. Overlay
  instances (what the viewer holds or sits in) are drawn after the world, over a cleared depth
  (`scene::overlay`), unculled and without levels: `overlay` ones with the scene's camera,
  `overlayView` ones with the overlay's own (its field of view and near plane). They are the
  `overlay` bucket, opaque parts first and transparent ones back to front.
- *Visibility* (`setVisibility`): lighting inputs for the whole instance, for content without baked
  inputs over its surface. The sun's visibility scales the sun and the sky's multiplies the ambient
  occlusion, both on top of any baked inputs.

The instance record grew to 208 bytes and the mesh record to 256; `MeshPush` carries the data
table's buffer. The timing file's counts add `gpuscene overlay draws` and `gpuscene changed joints`.

The retail side (`Mesh/StaticMeshDraw.inc`, `Mesh/StaticMeshScene.cpp`): the Vulkan
`StaticMesh::draw` is a touch. It keeps retail's early outs (the fade, the renderer's switches for
static meshes, roads and overgrowth, the material override flag), the lazy lightmap load and the
frame stamp, and hands the scene the template's mesh, the variant of the geom and lod the instance
holds, the matrix copied from the transform the object pushed, the fade as the opacity and the
lightmap as baked inputs. A StaticMesh is registered as an instance the first time it is touched
and removed in its destructor. Retail's distance LODs are not drawn (decision 10): each geom's lod 0
is simplified when its indices load (`staticIndices`, from the file's positions, which
`buildVertexBuffers` keeps for it), the levels are appended to the template's index range, and the
geom gets a variant of its own, lod 0 with the chain. An instance draws that variant unless the
engine chose a lod with `setLod`, which is drawn as authored. The object parameters,
the point-light gather (M6), the per-material frustum test and the statistics are gone, and so is
the streaming preload scan (`streamTouchGeometry`, `BF2Render.cpp`): pool geometry stays resident.
Static-mesh templates keep their technique bits but build no `RaShader` (`StaticMeshTemplate.cpp`;
bundled and skinned templates still build theirs, unused, until M6 removes the effects). Water
templates are instances whose materials are water surfaces (M5.11, Water below) and roads draw into
the ground overlay (M5.7). Under the expansion pack (`mods/xpack`, its night levels included) static
meshes are handed over the same way: retail's expansion arm (`staticMeshDrawExpansion`) differs only
in its lighting, which the scene's lightmaps and clustered lights replace. Checked on Night Flight by
eye (2026-12-02): the buildings and props draw and the placed lamps light them; the level reads as
dusk rather than night at the fixed exposure, which is M7's auto exposure.

The scene logs `[rend-vk] gpuscene: empty` when its last instance goes and its counts at the
renderer's level-unload event; `tools/rendvk/reload.txt` waits for the first after the disconnect.
With timing on, each frame's line carries counts (`Device::addCount`, `n:<name>=<value>`;
`frametimes.py` prints them per label): the scene's instances, live instances, changed transforms,
uploaded bytes, transparent draws and indirect draws (bins drawn); the culling pass's visible
instances, draws, level draws (draws of a coarser level), triangles and dropped draws (past a bin's
capacity, so 0 unless the capacities are wrong), copied into a readback buffer and read when it comes
round again, so up to three frames old; and the census of the engine adapter's walk (`Adapter/Census.cpp`):
objects, geometries by type, bundled part matrices and skinned bones and how many of each changed
since the geometry was last walked. The timing file's `cpu:` items time `object drawer` (the
adapter's deferred pass), `static mesh touch` (each touch) and `ground draw`.

### Engine adapter

Since M3.7 the Vulkan build has no `ObjectDrawer`. `Code/RendVk/Adapter/Drawer.cpp` defines the
factory that ModuleGeom registers as `dice.hfe.geom.ObjectDrawer`, so `Renderer::initialize`
creates the adapter in its place, and `Geom/ObjectDrawer.cpp` is the first file in
`BF2_REND_VK_REPLACED`. The adapter is the retail layer's side of the frame (Rules):

- **Its shape is the drawer's.** Every caller reaches the drawer through its hand-built 16-slot
  table (the world half and `renderScene` through `+0x10` to `+0x28`, the overgrowth through
  `+0x38`, the overgrowth and undergrowth through `+0x3C`) and its one-slot ECCore handler at
  `+0x04`, so the adapter keeps both tables with every slot at its offset. `BF2Render.cpp` calls
  the slots through the table in both flavours (`objectDrawerDraw` and the rest); the typed calls
  it made before would not reach the adapter.
- **The engine-facing half is shared, recovered code.** The two grid queries, the visual update
  (its x87 distance arm and the alternate-frame tick shared by every drawer), the per-object call
  (the decal call, the transform push, a part child's absolute transform) and the ECCore event that
  switches the visual updates to alternate frames moved out of `Geom/ObjectDrawer.cpp` unchanged,
  into `Geom/ObjectDrawerEngine.{h,cpp}`, which both flavours build. The adapter calls them in
  retail's order: `updateVisible` (`+0x14`) queries the collision grid and runs the visual updates
  on its set; `draw` (`+0x10`) runs the per-object call on that set, queries the non-collision grid,
  runs its visual updates and its per-object calls.
- **No sort and no occluders.** Retail's sort by geometry key, its occluder volumes and its culling
  against them are not run. No visual update depends on the order of the set: the weapon LOD the
  soldier reads (`SoldierAnimation.cpp`) is set outside the visual pass, by the fire and zoom
  components and by the soldier itself, and retail's comparator is not a strict weak ordering, so
  its order was arbitrary anyway. The occlusion queries had only retail's own overgrowth cells
  (`+0x38`) and undergrowth render (`+0x3C`) as callers, which the Vulkan build has not had since
  M5.5 and M5.6 (Trees and Scatter below), so reaching either logs `[FRONTIER]` and aborts.
- **The deferred pass** (`+0x18`) walks each object of both sets that is enabled and visible,
  follows its geometry chain (`+0xCC`) and hands each geometry to its type's part of the retail
  layer, by its template's class id: a static mesh's `+0x18` is its scene touch
  (`Mesh/StaticMeshDraw.inc`), a bundled mesh's its scene touch since M3.11
  (`Mesh/BundledMeshDraw.inc`, Bundled meshes below), a skinned mesh's its scene touch since M3.12
  (`Mesh/SkinnedMeshDraw.inc`, Skinned meshes below); any other class
  (the compiled roads, `CID_RoadCompiledTemplate`) is logged once and skipped until M5. Then it
  writes the census (`Adapter/Census.cpp`).
- **What it does not support.** The editor's entry points (`+0x1C`, `+0x20`, reached through
  `IRenderer::renderScene` and `slot_0x34`) log `[FRONTIER]` and abort; the editor stays on
  `RendDX9`. The `ObjectDrawer.*` console rows (`Adapter/DrawerConsole.inc`, included by
  `Geom/ObjectGeometryConsole.cpp`) read the values that describe the adapter (no occlusion, no
  overlay) and log and change nothing when set, and the culling overlay is not drawn.

On the fly-over, the D3D9 flavour with `ObjectDrawer.useOcclusion 0` and the adapter give the same
set sizes, visual updates and transform pushes in every frame past loading (M3.7's notes, measured
with a temporary per-frame counts file that M3.13 removed).

### Retail import

Since M3.5 the retail layer translates static meshes when they load (`Code/RendVk/Import/`). It is
the only code that knows the static-mesh technique bits; nothing native names it (Rules).

- **Parts.** The Vulkan `buildIndexBuffer` hands the file's indices to `retail::staticIndices`,
  which records each retail material (every geom, lod and material) as a part: its triangle-list
  range of the pool indices. A template of strips has them rewritten as lists, degenerate triangles
  dropped; no vanilla static mesh uses strips (all 1,105 are lists). The parts live in the template
  (`StaticMeshTemplate::m_import`).
- **Materials.** At the end of `finalizeMaterials`, `retail::staticMaterials` translates each part's
  material from its combo flags and its texture slots (1 base, 2 detail, 3 dirt, 4 crack, 5 normal,
  6 crack normal, fixed by `StaticMeshStateManager::createMaterial`). Without dirt or crack it
  becomes a standard surface: base and detail colour (detail on its own texture coordinate set, a
  straight multiply), the normal map as the base normal (`nbase`) or the detail normal (`ndetail`,
  and parallax detail drawn as plain detail), alpha modes 1 and 2 as cutout at 0.5 on the base
  times the detail alpha, as retail's alpha test reads them (`alphaTimesDetail`; the wire fences'
  cut-out is in their detail map). With dirt or
  crack it becomes an instance of the **retail static layers** (`Import/StaticLayersBlock.h`,
  `Shaders/staticlayers.slang` and its scene entry `staticlayersscene.slang`), a model the import
  registers: base times detail times dirt, crack blended over by its alpha, each on its own set; the
  normal map on the base or detail set, blended towards the crack normal map by the crack's alpha,
  as retail's static-mesh shader composites them, but in linear space and with crack drawn on every
  material that has it (retail draws crack only with a normal map). Roughness, specular occlusion
  and metalness come from a surface-class table on the texture paths (decision 11 as amended):
  vanilla's static textures are mostly shared atlases, so the classes are coarse; metalness is 0.
  Retail's gloss, the detail map's alpha (or `StaticGloss`, 0.1 by default, without a detail map,
  with an alpha test or where the detail map's format has no alpha), moves the roughness and the
  specular occlusion together between the class's values at gloss 0 and 1: as the standard
  surface's mask (`Mask::detailAlpha`) or the retail layers' (`kStaticLayersMaskDetailAlpha`), else
  as constants. Vanilla's detail alphas are low for most buildings (about 0.1 to 0.3).
- **Textures arrive later.** The texture manager gives a material's textures their images after the
  template has loaded, and reloads replace them in place. The model follows what the material names
  (flag, texture and coordinate set), and every imported instance is rebuilt before the next draw
  whenever a texture gets an image (`retail::refresh`, `texture::images`).
- **Lightmaps** become the draw's baked inputs, read with the texture coordinate set the template's
  lightmap stream holds (`m_extraUvCount`) and the instance's atlas offset: blue the sky's
  visibility as occlusion, green the sun's visibility as the shadow input, red the baked point
  lights times the light manager's single-point colour (`scene::retailLux` lux per unit). No
  material reads the lightmap, so M7 can replace baked lighting.
- **The scene mesh.** Once the materials are translated the template becomes a GPU scene mesh: its
  parts in the order of its material tree, a variant for every geom and lod with the lod's bounds
  (`staticVariant` maps a geom and lod to it). A rebuilt material instance is handed to the mesh's
  part (`gpuscene::setMaterial`).
- The scene mesh (and every instance of it) is removed, then the parts' instances are destroyed,
  when the template releases its shaders, before its textures. Each import logs a `StaticMesh import:` line with the counts per model.
- **Vegetation** (M5.5). A vegetation template (`m_isVegetation`: the trees, whose paths hold
  "vegitation") imports its leaf materials, the non-tiled ones retail draws with its leaf shader,
  as foliage surfaces with volume normals (Material system below); its bark stays a standard
  surface. Its vertices get the `foliage` attribute (`retail::staticWind`, filled after retail's
  vegetation pass has marked the leaf materials): the whole plant bends about its origin by the
  square of its height (1/512 per square metre, retail's sway grows with (R + y)²), leaves flutter
  by up to 4 cm, less in their lowest 3 m, and the occlusion is 1: retail's per-vertex leaf value is
  the tree's shadow-map sample, which the trees carry as their instance's visibility instead. Every
  variant's bounds grow by the wind's reach (twice the largest bend plus the largest flutter).

### Bundled meshes

Since M3.11 bundled meshes (vehicles, weapons, props with moving parts) draw from the GPU scene as
jointed meshes. Their import is the retail layer's (`Import/BundledMesh.{h,cpp}`); it is the only
code that knows the bundled technique names and texture slots.

- **Geometry** (Mesh geometry above): the file's float vertices in the renderer's layout, the part
  of each vertex its joint, and each part's bounds in its own space, from the vertices that name it.
  Part vertices are in their part's own space, which is why an instance hands the scene its world
  bounds.
- **Parts and levels.** Every retail material (every geom, lod and material) is a part, its range
  of the file's triangle lists. A blended material holds `m_u2` index orders sorted for views from
  around the mesh; the first is drawn (the transparent bucket sorts instances, not triangles). Each
  geom's lod 0 gets generated levels (decision 10), simplified per part as for static meshes; parts
  share no vertices and every vertex names one part, so no level joins two parts.
- **Materials** become standard surfaces (`translate`): the colour map as the base colour, the
  `_b` normal map (texture 1, which the state manager loads only at the highest shader quality),
  roughness and specular occlusion from a class table on the colour map's and template's paths
  (decision 11 as amended), moved together between the class's values at gloss 0 and 1 by retail's
  gloss: the colour map's alpha with a `colormapgloss` technique (`Mask::baseAlpha`), else the
  normal map's alpha where its format has one (`Mask::normalAlpha`), else the template's
  `StaticGloss` for the material (0.15 unless the content sets it; taken at most 1) as constants;
  metalness is 0. The GI map (vanilla's are grey burn and grime maps over the
  base colour's coordinates, mostly the wrecks') multiplies the base colour as a detail colour on
  the same set, since retail multiplies diffuse and specular by it: as ambient occlusion alone it
  would vanish in the sun. Where retail binds the SpecularLUT as the GI map (a non-`_b` map in slot
  1), there is none. Alpha kinds: opaque; blended (two-sided, as retail draws it); alpha-tested at
  127/255, or, for the `alpha_test` with `colormapgloss` techniques, cut by the colour's brightness
  at 15/255, retail's colour-keyed test (`alphaFromBrightness`). `animated` techniques animate
  their texture coordinates (set 0 plus set 1 through the instance's texture transforms). The
  `alpha_one` additive glows (light coronas retail fades by a visibility ray, `BMadditive`) are
  glare sprites since M6.9 (Glare sprites below). Environment maps are dropped (decision 8), and so are the
  SpecularLUT and the cockpit's static sun.
- **The touch** (`Mesh/BundledMeshDraw.inc`, the Vulkan `BundledMesh::draw`, and
  `Mesh/BundledMeshScene.cpp`) keeps retail's early outs, the height probe every other frame, the
  zero-matrix marker (part 1 holding it points every part at part 0) and the first-person decision,
  and hands the scene the variant of the geom and lod (lod 0 with its levels unless the engine set
  one), the part matrices as joints with part 0's as the transform, their world bounds (each part's
  box placed by its matrix; hidden parts, with a zero matrix, left out), the fade as the opacity,
  the UV matrices as texture transforms, first person as an overlay layer (`overlayView` for the FOV
  override, which retail draws with the second render view; `overlay` for the local player's vehicle
  in first-person view, which retail draws with the main view's projection), and as its visibility
  the sun factor retail computes from the light manager's simple shadow map and, under a roof (the
  height probe's upward ray), a sky visibility of 0.35, chosen by eye. A BundledMesh becomes an
  instance at its first touch and is removed in its destructor; the template's mesh, materials and
  geometry go before its states release their textures.
- **First person** draws in retail's place, after the world's transparent passes: the world half
  clears depth and draws the overlay bucket (`scene::overlay`) with the second render view's
  projection for own-view instances. Retail's depth-only queue (`RSMTZOnly`, `BMZOnly`) holds only
  the depth of first-person opaque materials, written before the terrain so that the world behind
  them is rejected early; nothing else reaches it, so it is not mapped, and the early rejection is
  not done.
- **Ambient from the hemi map**: the per-instance sun and sky visibility above stand in for it. The
  hemi map's ground colour is not read (M7 decides on ambient).
- Point lights, dynamic shadows and the shadow fade are M6; meshes drawn as particles
  (`MeshParticleMesh`) are M5.

### Skinned meshes

Since M3.12 skinned meshes (soldiers and their first-person arms, kits, flags, parachutes, antennas)
draw from the GPU scene as jointed meshes whose vertices blend two joints, skinned in the scene's
vertex shader (decision of 2026-11-29: no compute pre-pass). Their import is the retail layer's
(`Import/SkinnedMesh.{h,cpp}`); it is the only code that knows the skinned technique names, texture
slots and palettes.

- **Joints.** Retail keeps up to four palettes per lod, one per material, each a list of entries (a
  skeleton bone and a matrix of the part's own), and a vertex names two entries of its material's
  palette. The import lays a lod's palettes end to end as the lod's joint list and remaps each
  vertex's two indices into it by the material whose vertex range holds it; the weights are the
  file's weight and one minus it. Each joint keeps the box, in the bind pose, of the vertices it
  moves.
- **Parts, levels and variants** as for bundled meshes: every retail material (geom, lod, material) a
  part, each lod a variant, each geom's lod 0 given generated levels (decision 10), simplified in the
  bind pose.
- **Materials** become standard surfaces: the colour map as the base colour; the normal map
  (texture 1) as it is when it is a tangent-space `_b` map, converted when it is an object-space
  `_b_os` map (below); alpha-tested techniques (`alpha_test` in the name, from `readMaterials`) cut
  at 127/255 and draw both faces; roughness from a class table on the colour map's and template's
  paths (decision 11 as amended; heads 0.5, flags and cloth 0.85, the rest 0.7), and a specular
  occlusion likewise (heads 0.8, flags and cloth 0.4, the rest 0.5: fabric), metalness 0. Retail's gloss
  (the normal map's alpha), the SpecularLUT, the `humanskin` path, the light easing and the point
  lights are not used.
- **Object-space normal maps** (`Import/ObjectNormals.{h,cpp}`): 13 vanilla maps, the soldiers' and
  the parachute's. The map's top level is read back from the GPU once it has its image, and a worker
  thread renders the mesh's triangles into its texture space: each covered texel's object-space
  normal is expressed in the tangent frame interpolated from the triangle's vertices (as the scene
  builds it). Mirrored geometry samples the texels of the copy the map was made for, so each
  triangle is mirrored across x, y or z when that clearly fits its vertex normals better; uncovered
  texels take their covered neighbours' normals eight texels out. The result is a BC5 texture with
  its mip chain. A map shared by two meshes (four in vanilla) is converted once, from the first, and
  the second is compared with it and the agreement logged. Until a conversion is done the material
  has no normal map; then the skinned materials are rebuilt (`normals::poll`).
- **The touch** (`Mesh/SkinnedMeshDraw.inc`, the Vulkan `SkinnedMesh::draw`, and
  `Mesh/SkinnedMeshScene.cpp`) keeps retail's early outs, the height probe, the distance and the lod
  selection (for the engine's readers of the lod), the sun factor and the first-person decision, and
  hands the scene the variant (lod 0 with its levels unless the engine set a lod), and that lod's
  joints: each palette entry's matrix times the engine's bone matrix times the transform, as affine
  transforms (retail's shader reads both as 4 by 3), the identity without a skeleton and zero for the
  excluded part (so its vertices fold to the instance's origin, as in retail); their world bounds
  (each joint's box placed by it), the fade as the opacity, first person as an overlay layer
  (`overlayView` for the FOV override, the first-person arms), and the sun factor and the roof as its
  visibility, as for bundled meshes. A SkinnedMesh becomes an instance at its first touch and is
  removed in its destructor; the template's mesh, materials, conversions and geometry go at the start
  of `destroyMembers`.
- Not drawn: point lights, dynamic shadows (M6). Retail's `SkinnedMeshRenderer` submission is not
  made.

### Terrain

Since M4.6 the Vulkan flavour has its own terrain object (`Adapter/Terrain.cpp`, the engine
adapter's): `RendVk.cmake` leaves the retail terrain's translation units out (`Geom/Terrain.cpp`,
`TerrainDraw.cpp`, `QuadPatch.cpp`, `SurroundingPatch.cpp`, `RaQuadPatchAdapter.cpp`, the editable
terrain's, `TerrainLightSampling.cpp` and `TerrainCullerConsole.cpp`), and the adapter defines the
class `Geom/Terrain.h` declares, so the engine finds the object where it did: `terrain.create` and
`terrain.load` in every level, the same table and fields for every reader. It has no patches, ring
geometry, LOD tables or culler; the native ground (Ground below) draws the terrain, the ring
included, from the heightmap cluster's heights. The retail helpers other code shares stay the
bodies retail builds: `Geom/TerrainShared.inc` (the origin scratch, `TerrainRawReader`, the detail
texture record, the texture release), `Geom/TerrainDrawShared.inc` (the renderer's statistics, the
shadow records, the frustum and box test, the sky light) and `Geom/TerrainAabb.inc`, included in
place by their retail units and by the adapter.

What the object keeps, with retail's console semantics: the sun and GI colours (stored at a quarter
and a half, clamped), the ambient and GI high and low colours, the far tiling, the draw gates and
render style, and the water's colours, scroll, speed, normal map and specular values in its record
and material block. The native lighting takes its sun from the light manager (`Scene/SceneLight.cpp`);
the water's settings go to the native water each time they change (M5.11, Water below; the roads no longer read the terrain's since M5.7: the ground lights them). The per-patch answers (height range,
colour map, lightmap, no-detail flag) that only retail's undergrowth read stop with a log line since
M5.6, whose undergrowth reads the stitched maps instead (Scatter below). Since M5.11 the water's setup and draw do nothing (the native water draws it) and its per-frame constants step converts Water.con's settings and places the sea (Water below). The slots only
retail's own load and draw reach (`buildSurroundingGeometry`, `buildLegacyBaseGridVertexTable`,
`drawTechniquePass`, `drawDepthComplexity`) and the editable terrain's factory stop with a log line.
The culler's LOD switch distance, which the video options' terrain quality sets, is logged once and
not used: the ground's ranges follow the view. The `terrainCuller.*` console objects are not
registered (no vanilla level sets one). The streaming scan has nothing to preload: the maps are
resident.

**The file** (`Import/TerrainFile.{h,cpp}`) reads `terraindata.raw` as `Terrain::load` reads it,
version 0x18 on: the header into the object's fields (scales, patch size and count, the map base
names, far tiling, sun, GI and water colours), the detail textures and the low-detail texture under
retail's mip classes and its quality rule, then per patch in file order its grid position, height
range, corner, the detail layers it has and its maps (colour, the two detail maps, low detail,
lightmap) by name, and the ring's slots with each slot's placement and maps. It skips the patches'
vertices and layer index lists, the LOD tables, the ring's heights and normals and the culler's tree,
and logs a `terrain file:` line (Dalian Plant: version 26, 8 by 8 patches of 128, 6 detail textures,
13 patches without layers, 3 ring slots; FuShe Pass and Karkand have 8). Earlier versions and
compact content (decision 12 of M3) are refused with a log line, and the terrain has no maps; no
vanilla level is either.

**Terrain quality.** The engine's terrain quality (video option 0) sets the low quality at load, as
retail does, and the video options change it at run time through `setLowQuality`, which reloads as
retail's `reloadForLowQuality` does: at low quality the detail textures and the patches' detail maps
are released, otherwise read again from the file. The surface then has no layers and the import
builds no weights (decision 10 of M4), and the instances and maps are rebuilt before the next frame.

**The terrain's import** (`Import/Terrain.h`, M3.10) is the only code that knows retail's terrain
textures and tiling. Each detail texture becomes a layer of the surface: its colour (and its
`_normal`, `_side` and `_sideNormal` companions, none of which vanilla ships), weighted by its
channel of the patch's detail maps (layer i: map i / 3, channels blue, green, red; in the stitched
weights slice i / 3, channel i % 3), top-mapped or, plane-mapped, triplanar, with retail's tiling turned into scales per metre; retail's detail factor
of 2 in gamma space is a linear colour factor of 2^2.2. Roughness and specular occlusion come from
a class table on the texture names (decision 11 as amended; grass and the default 0.1, sand and
gravel 0.15, rock and tarmac 0.2, mud 0.3, snow 0.5: retail's terrain has no sun highlight, and
since 2026-12-02 dry ground keeps little of one), and the environment-mapped layers, whose reflection is dropped, are classed wet
(occlusion 1). Since M4.3 the patches' maps are stitched into whole-terrain textures
(`Import/TerrainMaps.{h,cpp}`, with texture composition, a patch a cell): the colour maps are the
macro colour, the detail maps the weights (each patch's layers only, normalised), the low-detail maps
the strengths and the lightmaps the baked map (green the sun's visibility as the shadow input, blue
the sky's as occlusion). The ring's colour and low-detail maps are stitched over the whole cluster,
3 by 3 cells of the primary's size, each ring patch turned back by its placement into world axes
(most slots' placements swap or mirror the axes), the centre cell from the patches' stitched maps.
The maps carry no duplicated border (M4.1), so every texel is kept: texel k of a colour, detail or
low-detail map is centred k + 1/2 texels into its patch, within half a texel of where retail draws
it, and texel k of a lightmap at k texels, where the generator put it; a missing map leaves white
(no weights). The maps come from the file's patch and ring records. They are stitched when the terrain first draws, since most of the maps get new images
in place between the load and the first frame (238 of 326 on Dalian Plant), and again when one of
their sources gets a new image, and logged as a `terrain maps:` line with their sizes and memory (Dalian Plant 31.2 MB).
At low terrain quality the instance has no layers and no weights are stitched; the debug-hidden layer reads no weight. Retail's
low-detail term becomes two variation terms of the terrain's low-detail texture (blue on the top
plane, and red on the top plane with green on the sides), contrast 2.2, since retail multiplies in
gamma space; the ring has an instance of its own because its terms tile by their own constants. Since
M4.5 the import sets no fade distances: the surface's native default applies (35 to 80 m, M3.10's
look, whose fade followed the culler's LOD 0 morph distances, 35 to 79 m unzoomed), and the ground
divides the distance by the view's zoom as retail's culler multiplied its distances. The layers fade to white and the terrain's far roughness, so into the macro colour as before. The
instances are made with the maps, rebuilt when a texture gets an image or the terrain
quality or hidden layer changes, and destroyed with the terrain (and taken from the ground first).

### Heightfield

Since M4.2 the native terrain's ground is a list of height regions (`Heightfield/Heightfield.h`,
decision 4 of M4). A region is a grid of 16-bit samples over a world rectangle: its origin (the world
x and z of sample (0, 0)), its sample spacing along x and z, its size, its height scale and offset
(metres = stored / 65535 × scale + offset), a priority and the diagonal its grid squares split along.
Any number of regions works, one included; where they overlap, the one of higher priority is the
finer ground, and a point's ground is that of the covering region of highest priority. For each
region the heightfield holds two bindless textures, made with the level and destroyed with it:

- heights, `r16Unorm`, texel (c, r) sample (c, r), rows along z;
- normals, `rg16Float`, the same size: the unit normal's x and z, its y positive. A compute pass
  (`csNormals`, `Shaders/heightfieldpasses.slang`) makes them from the heights before the first
  scene pass after the load: each sample's normal is the sum of the face normals of the grid
  triangles that meet at it, as the region's split divides the squares (an edge sample takes the
  triangles inside the grid only). It takes a rectangle of samples, so changed heights can be
  recomputed in part (`recomputeNormals`). Since M4.5 it has its full mip chain, made after every
  normals run (`csNormalsMip`): each texel the unit normals of the level above averaged over its
  footprint (a tent of bilinear reads where the texels' centres map, so odd sizes stay aligned),
  renormalised.

Shaders find them through the region table (`Heightfield/Blocks.h`, a storage buffer whose index is
`heightfield::table()`): a header row with the count, then per region its placement (origin and
reciprocal spacing), its scale (spacing, height scale and offset), its two texture indices and size,
and its priority and split. `Shaders/heightfield.slang` reads it for any pass that needs the ground:
`regionCovers`, `regionSampleHeight`, `regionHeight` (the plane of the grid triangle under a point,
as the split divides the square: the ground the region describes, not a bilinear blend) and
`regionNormal` (the normals filtered, for shading) and, since M4.5, `regionNormalGrad` (with the
mip a pixel's footprint chooses). This is the mapping M5's vegetation, decals and
roads sample (decision 8). `heightfield::query` evaluates the ground at world points on the GPU
through the same module (`csQuery`: the covering region of highest priority), for checks.

**The retail import** (`Import/TerrainHeights.{h,cpp}`) copies the engine's heightmap cluster when
the terrain has loaded (from `terrainLoaded`, `Import/Terrain.cpp`; released from `terrainRelease`),
so the drawn ground is the ground physics uses (decision 1). It gives two regions, both split along
the diagonal from (x + 1, z) to (x, z + 1) as every tile is (M4.1):

- the primary, sector (0, 0), at its full resolution, priority 1 (an 8-bit tile would be widened by
  256);
- the ring merged into one coarse region over the whole cluster at the ring's spacing, priority 0.
  Every ring tile must have the same size and scale and span its sector, or the ring is left out
  (logged). Where neighbouring tiles disagree on their shared edge, the merged grid takes the tile
  physics reads at that point (a point on a boundary belongs to the sector after it), except on the
  primary's edges, which take the primary's heights (the finer side's, decision 4). Under the
  primary it holds the primary's samples at the ring's spacing (every 4th on the 2048 m levels).
  Its unit is the ring's step / 256, so a ring sample is stored exactly and the primary's samples
  under it to within 3.2 mm.

The ring's inner edge keeps the cluster's step where physics has one (up to 147 m on Midnight Sun);
retail's drawn ring, which `tools/rendvk/terrain_census.py` reads from `terraindata.raw`, matches the
cluster's ring away from that edge and at the edge follows neither side exactly (M4.2's notes). Each
load logs a `terrain heights:` line with the cluster and a `heightfield: region` line per region.

`BF2_REND_VK_HEIGHTFIELD_CHECK=1` queries the regions on the GPU once after each load, at every
primary sample, every ring sample outside the primary and 200,000 random points, and logs the largest
difference from the cluster's `getHeightInWorldCoords` in three classes: the primary, the ring, and
the seams (within a ring cell of a boundary between tiles, where the tiles disagree).
`BF2_REND_VK_HEIGHTFIELD_DEBUG=1` draws each region's grid as lines over 129 samples around the
camera, at the samples' heights lifted 0.15 m and coloured by their normals (the ring's darker),
where no region of higher priority covers them; it draws after the terrain's surrounding ring.

### Ground

Since M4.4 the native terrain's level of detail is a CDLOD quadtree over the heightfield's regions
(`Ground/Ground.h`, decisions 2, 4 and 7 of M4), built on the CPU whenever the regions change
(`heightfield::generation`); the retail import's `terrainRelease` drops it with the heights
(`ground::releaseTree`, M4.7), so no tree outlives its level. Each node is a square drawn with a grid of 32 by 32 squares, so its
spacing halves with each level:

- **The roots** are a uniform grid. The leaf is the finest region's spacing times 32 (64 m on
  vanilla); the root is the largest power-of-two multiple of it that tiles the regions' bounding
  rectangle exactly (or failing that the largest no wider than it, the grid reaching past). The
  retail regions give 3 by 3 roots of a sector (2048 m, or 1024 m on Karkand), so the primary is
  the centre root. A region whose edges are not on the leaves' boundaries is logged.
- **A node reads the finest region that covers it whole**, and none when none does: such a node is
  never drawn, only split. It splits while its spacing is coarser than the finest region that
  overlaps it, so a node straddling a region edge still reaches the finer region, and a coarse
  region is not tessellated past its data (the ring stops at 8 m, the primary at 2 m).
- **Its height range** covers the samples of its region and of every region at least as fine that
  touches it (the finer side's heights where regions meet, M4.5's edge rule), one sample wider each
  way, and its children's. The heightfield keeps a CPU copy of each region's samples for this.

The node table (`Ground/Blocks.h`, `GroundNode`, 48 bytes) lists roots first and every node after
its parent. Each frame the scene runs the selection for the main view before its pass opens
(`ground::update`, after the heightfield's work): `csSelect` (`Shaders/groundpasses.slang`) runs one
thread per node. A node is drawn when its box is in the view, every ancestor splits and it does not;
a node splits when its box comes nearer than the next level's range. A child that stays outside its
own level's range is drawn by its parent as a *quarter*: the child's square at the parent's level,
with the half grid. Each view has a node list: a header with four indexed indirect draws, one per kind
of item (full node or quarter, times the triangle split of the node's region; the instance count
is the kind's item count and the first instance its first item), the draw count, the items dropped
past the capacity and the nodes in view, then the items, 8 bytes each (the node, and the level
whose grid draws it with a quarter flag), the capacity of each kind in kind order. The capacity is
the node count, so nothing is dropped. `Shaders/ground.slang` reads the table and the lists for
later passes.

**Ranges.** The finest level's range is the larger of the distance at which its squares cover 4
pixels (the view's pixels per unit at distance 1, so a zoom adds detail) and 4 times its node's
side, which keeps neighbouring nodes within one level; each coarser level's range is twice the one
below. A level's vertices morph to the coarser grid from 66 % of the way between the finer level's
range and its own, up to its own (`GroundView.levels`). Where a coarse region stops splitting next
to a finer one, neighbours can differ by more than a level; the edge rule (decision 4, below) joins
them.

**The draw** (since M4.5, `ground::draw`, `Shaders/grounddraw.slang`): the scene draws the main
view's list in the terrain's place (Terrain above) with one multi-draw of a shared grid mesh. The
index buffer holds four ranges, the full grid of 32 by 32 squares and the quarters' half grid, each
split along either diagonal, and names vertices by column and row; there is no vertex buffer, and
each item is an instance. `placeGroundVertex` (`Shaders/ground.slang`, shared with the check):

- a vertex sits on its node's grid (a quarter's on the half grid at its parent's spacing) and
  morphs towards the coarser level's grid by its distance from the camera (taken at its unmorphed
  point and height, as Strugar's CDLOD does). An odd column moves one square back along x, an odd
  row one along z; where both are odd the vertex lies on the coarser square's diagonal and moves
  along it, to (-1, +1) with the anti-diagonal split and (-1, -1) with the main one, so a fully
  morphed grid is the coarser grid with the same split;
- its height is the ground at its point: the covering region of highest priority, so on a region
  edge the finer side's. At its region's own spacing, unmorphed, it is a sample, and with the
  region's split the drawn triangles are the region's ground (for the retail import, physics);
- the edge rule: a vertex on its node's edge looks half a square across it; where the region there
  is coarser than the node's grid, the vertex keeps its point and takes the height of that region's
  edge as its own nodes draw it, between the two of their vertices around it, each morphed by its
  own distance. No table is built, so any number of regions works. A region whose spacing is no
  level's spacing cannot be found this way; the tree's build logs it.

Each pixel shades the terrain surface of its item's region (`ground::setSurface`, one instance per
region; the retail import gives the primary the patches' instance and the ring the ring's), with
the region's normals sampled with the mip its footprint chooses, lit by the frame's light. The
surface's layer fade takes the view distance over the view's zoom (`scene::View::zoom`, which the
adapter fills from `IRenderView::getZoom`), so a zoomed view keeps the layers on what it magnifies.
Depth is tested and written, front faces counter-clockwise seen from above, as the M3 terrain's.

`BF2_REND_VK_GROUND_CHECK=1` reads every frame's node list back and compares it with the same
selection on the CPU (`cpuSelect`); items whose node or an ancestor had a test within 1e-4 of its
threshold are counted apart, as the GPU's rounding may decide those either way. Since M4.5 it also
places every vertex of up to 128 items of each kind with the draw's own function (`csCheckDraw`),
reads them back and compares on the CPU: each unmorphed vertex with the ground (5 mm), each
triangle of an unmorphed square at its region's spacing at its centre with the ground (which shows
the split), and each edge vertex with the item across the edge, on the line between that item's
edge vertices around it (a crack above 1 cm). It logs a summary every 600 frames and when the
device is destroyed. `BF2_REND_VK_GROUND_DEBUG=1` draws the selected
nodes' outlines on the ground over everything, coloured by level (quarters darker). The timing
file's counts add `ground nodes`, `ground visible nodes`, `ground full nodes`, `ground quarters`,
`ground dropped` and `ground triangles`, and its `cpu:ground select` item times the CPU side.

### Trees

Since M5.5 the Vulkan flavour has its own overgrowth object (`Adapter/Overgrowth.cpp`), as M4.6 did
the terrain: `RendVk.cmake` leaves out the retail overgrowth's translation units
(`Geom/Overgrowth/OverGrowth.cpp`, `OverGrowthLoad.cpp`, `OverGrowthCells.cpp`,
`OverGrowthCellRender.cpp`, `OverGrowthRender.cpp`) and the adapter defines the class
`Geom/Overgrowth/OverGrowth.h` declares, so the level's pre-load creates it, the resource manager
pre- and post-loads it, its console rows (`OverGrowthConsole.cpp`) and the video options' quality
scale reach the same fields, and the level's unload deletes it. The retail bodies both flavours
need moved unchanged into `OverGrowthTables.inc` (the material and type tables, the path, the plain
fields) and `OverGrowthShared.inc` (the shadow-map sampling and the basis helper the light manager
shares), included in place by their retail units and by the adapter.

Every vanilla tree is a placed object with `Object.isOvergrowth 1` (M5 decision 1):

- **Adopted at the pre-load**, as retail's `addStaticObjects` does: each such object's geometry
  component is cleared, so the engine adapter's walk no longer meets it, and its geometry is kept.
  The object, and its collision, stay the engine's.
- **One instance each at the post-load**, once the templates and their textures have loaded: an
  instance of the template's imported mesh (Retail import above), placed by the object's
  transform, live with no touch per frame (decision 2). Its cull size is its radius (the bounds'
  reach plus the wind's, times the largest scale) over the view distance (`Overgrowth.viewDistance`
  times `viewDistanceScale`), so it draws to that distance unmagnified and further when zoomed
  (decision 11), with a dithered fade over 5% of the squared distance (about 12 m at 500 m, near
  retail's cell fade). Its visibility is `OvergrowthShadowmap.raw` sampled at the tree, f, as
  retail's vegetation lighting uses it: the sun times f², the sky times f.
- **`render`**, from the world half where retail's overgrowth render was, is the frame's only call:
  it compares `renderer.drawOvergrowth` and the view distance with what the instances hold and
  changes them only when either changed.
- **The instances leave at `clear`**, on the level's unload (`overgrowth: N tree instances
  removed`).

Not native: retail's camera cells, patches and generated overgrowth (the editor's), its `_lod`
cell meshes (the scene's levels replace them: since M5.12 thinned leaf cards and an impostor,
Impostors below), its atlas, density map and occlusion queries. `Overgrowth.preLoad`, which every level's `Overgrowth.con` runs, logs what it
skips (the cell atlas and the generated types). The slots only retail's cells and load reach stop
with a log line; the editor's console commands (painting, exports, save, regeneration) log and
change nothing. The shadow collection is M6's.

`BF2_REND_VK_TREE_CHECK=1` compares every tree's instance with its object every 600 frames and logs
`overgrowth check:` (trees, instances live, transforms that differ, objects gone, objects with a
geometry again, objects with a collision mesh). Vanilla counts: Dalian Plant 752 trees of 13
templates, FuShe Pass 2,392 of 21, Karkand 747 of 21.

### Impostors

Since M5.12 a mesh's chain may end in an impostor (`Impostor/Impostor.{h,cpp}`, M5 decision 4):

- **The atlas.** Each impostor holds two RGBA8 atlases of 8 by 8 views, 48 texels each (384 by 384,
  five mips, 1.5 MB with both): the base colour (sRGB-encoded) with coverage in alpha, and the
  octahedral normal (the volume normal where the surface has one), the depth across the sphere and
  the transmission's share of the base colour. The views are an octahedral grid over the upper
  hemisphere (or the whole sphere), each an orthographic picture of the variant's bounding sphere.
- **The bake.** When the content loads, and again when its textures get their images, the import
  queues a bake (`impostor::bake`); the next frame, after the GPU scene's records are uploaded and
  before the scene pass, a hidden instance of the mesh is drawn into the atlas, view by view, with
  each part's model through the bake pass (`impostor::kBakePass`; `gpuscene::drawInstance`). A model
  offers itself by an entry for that pass whose fragment stage evaluates its surface and writes it
  unlit (`meshscene.slang`, `meshBake`): the standard surface, the foliage surface and the retail
  static layers do. Mips average the coverage and weight colour, normal, depth and transmission by it,
  and the coverage-preserving step (`Texture/Coverage.h`) keeps the alpha's coverage at the cutoff.
  At most eight bakes a frame.
- **The draw** (`Shaders/impostorscene.slang`). The quad faces the camera through the sphere's
  centre, grown to cover the sphere's outline in perspective. A pixel finds the three grid views
  around the direction from the centre to the camera, with barycentric weights, reads each where the
  pixel's ray meets that view's plane, and blends them by coverage; below the cutoff it is
  discarded. It is shaded by the shared light model with the instance's visibility and tint (roughness
  and specular occlusion from the impostor's description), through the air, and writes the depth its
  views recorded. Not swayed by the wind. It draws in the scene pass (no cut-out prepass: it writes
  its own depth).
- **Which meshes.** The retail import gives every vegetation template's geom 0 one, lit as its
  leaves (Retail import, Trees). Nothing else has one yet; M7's draw distance may add more.

`BF2_REND_VK_LEVEL_PIXELS=<n>` replaces the one-pixel threshold of every chain (a debug view: 1000
draws every chain's last level, so impostors can be compared with their meshes up close).
`tools/rendvk/impostors.txt` views Dalian Plant's stand from 60 m to 450 m, zoomed and from above;
run as it is, with `BF2_REND_VK_LEVEL_PIXELS=0.001` (meshes only) and with 1000 (impostors only).

### Scatter

Since M5.6 ground cover is generated on the GPU each frame (`Scatter/Scatter.h`,
`Shaders/scatter.slang`; M5 decisions 3 and 14). A *layer* is a density map over the world's x and z
(its own origin and spacing) and a list of *types*, each a GPU-scene mesh variant with its rules:
plants per square metre at density 1, a scale range, a slope range of the ground's normal, how far
it leans onto that normal, its ground tint and its range.

- **Generation.** Before the culling pass (it is the scene's transient stream's writer), one thread
  per cell of 4 m around the viewer and type walks a fixed set of candidates placed by hashes of the
  cell's coordinates, so plants stay put as the viewer moves. A candidate is kept with the
  probability the density map gives at its place, set on the heightfield's ground with its normal,
  dropped outside its slope range, and written as one row of the stream, which the scene culls,
  bins and draws with everything else. Nothing is kept between frames.
- **Thinning.** Each plant draws to its own distance, hashed between the fade start and the range;
  its cull size is its radius over that distance, so the scene's dithered fade takes plants out one
  by one, the same ones each time.
- **Reach.** The cells within the range in every direction, and inside the frustum out to the range
  times the square root of the view's zoom (a zoomed view culls by projected size and draws
  further; its narrower frustum keeps the cost about the same).
- **The ground.** The ground's colour at the root, times a scale, mixed in by the type's ground
  tint, is the plant's *tint*, a per-instance multiplier on its base colour and transmission
  (`InstanceDesc::tint`, kept within 1); the ground's baked sun and sky are its visibility.
- **The stream** lists every type's variant (a stream may list several since M5.6; each bin's
  space counts the variant that puts the most parts there) and reserves each type's density times
  its layer's peak coverage (the densest disc of the range, which the layer's owner gives) over
  twice the disc of its range, at most 65,536 rows. It is made again before a frame's culling only
  when its variants change or it needs more rows. The frame's counts are `scatter rows`, `written`
  and `overflow` (past the rows) in the timing file.

The wind's phase is a hash of the instance's place since M5.6, since a stream's rows move from frame
to frame.

The retail undergrowth goes through it (`Adapter/Undergrowth.cpp`). The Vulkan flavour leaves out
`Geom/UndergrowthSystem.cpp`, `UndergrowthSystemLoad.cpp` and `UndergrowthSystemRender.cpp`; the
adapter defines the class `Geom/UndergrowthSystem.h` declares, so the factory, `Undergrowth.load`,
the console rows (`UndergrowthSystemConsole.cpp`, which stays), the video options' view-distance
scale and the level's unload reach it. The bodies both flavours need moved unchanged into
`Geom/UndergrowthShared.inc` (the object, its small slots and the density queries),
`UndergrowthLoadHelpers.inc`, `UndergrowthLoadShared.inc` (the type constructor, the sway tables,
`Undergrowth.dat`) and `UndergrowthConfig.inc` (`Undergrowth.cfg`'s read, included inside `load`).
The load reads the cfg, the `.dat`, the atlas's first page and `Undergrowth.raw` as retail does,
then makes:

- one scene mesh of every type's mesh, a variant each, with one foliage surface over the atlas cut
  out at the level's `AlphaRef`; up normals as volume normals (each plant stands on the ground's
  normal, as retail rebases it); the sway (0 at the root, `TypeSwayScale` at the top) times
  `SwayScale` as the bend weight, a 2 cm flutter at the top; `Skew` baked (the top corners raised
  from the bottom ones by the type's height);
- one layer per material with types: an R8 map of its texels in `Undergrowth.raw`, placed as
  retail's `worldToDensityCell` reads the map, and its types with retail's lattice turned into a
  plain density (floor(sqrt(d) * cell)^2 / cell^2, cells of the patch's size over 15), its size and
  slope ranges, standing fully on the ground's normal, `TerrainColorScale` as the ground tint; its
  peak coverage is the share of its texels in the densest square of the view distance's radius.

Its `render`, where retail's was in the world half, hands the scatter the view distance times its
scale, the fade over its last `ViewDistanceFadeScale`, the switch (`renderer.drawUndergrowth` and
`undergrowth.enabled`) and the ground (`retail::terrainGround`: the patches' stitched macro colour
times retail's detail factor, 2 in gamma space, and the lightmap's green and blue). The density
queries stay retail's. Not native: retail's cells, patches and buffers, its effect, its wind waves'
upload, and the editor's rebuild for a level without `Undergrowth.dat` (logged).
`tools/rendvk/grass.txt` views Dalian Plant's ambient grass standing, prone, in the wind, after a
step, from above, zoomed, and with the range halved and the grass switched off.

### Ground overlay

Since M5.7 what is painted onto the ground (roads, flat markings) is drawn into the ground overlay
(`Overlay/Overlay.h`, `Shaders/overlay.slang`, `overlaywrite.slang`; M5 decisions 5 and 15) and the
ground blends it into its own inputs, so nothing floats, sinks or fights the ground in depth.

- **Levels.** A clipmap of 1024² levels from 2 cm a texel, each twice the one before, as many as
  reach past the view's range (8 for retail's ranges: out to 1.3 km, 64 MB): two layers of two 2D
  arrays, the colour (RGBA8 sRGB, premultiplied, alpha the coverage) and the material (the normal's
  x and z as n × 0.5 + 0.5 and the roughness, premultiplied). A level's window follows the camera in
  steps of 16 texels and scrolls toroidally: a texel holds whichever world texel of the window falls
  on it modulo 1024, and the ground samples with wrapping, so a move redraws only the rows and columns
  it uncovered.
- **Drawing.** Before the scene pass (`overlay::update`, after the composed textures) each level that
  moved or has changed rectangles opens a pass on its layers and, for each rectangle (split where the
  window wraps), clears it and draws the writers' pieces that reach it from above, in order, blended
  "over" with premultiplied results. At most two levels' worth of texels a frame, finest first; a level
  past the budget keeps its window and what it holds, and one never drawn is not sampled.
- **Writers.** A mesh is a vertex range of the geometry pool read through attribute descriptions
  (position, two texture coordinate sets, a coverage) and 16-bit indices, cut into pieces with their
  bounds and a standard surface each; a writer places a mesh with a transform and an order. The
  write pass evaluates the standard surface as on a mesh facing up (its tangent frame from the screen
  derivatives): its base colour, normal and roughness are what the writer leaves, its coverage the
  vertex's times the surface's alpha (blended; 1 opaque; 0 where a cut-out clips). A surface's set 0
  reads the mesh's first set, any other its second. Adding or removing a writer redraws its
  rectangle; `invalidate` redraws everything (materials whose blocks changed).
- **The ground.** `psGround` takes the level whose texel matches the pixel's footprint across its
  narrower axis (the sampler's 16× anisotropy covers the longer one; one mip per level), or a coarser
  one where that level's window does not hold the point 8 texels from its edge; it crossfades to the
  next level as the footprint grows and over the 32 texels before the edge, and fades out past the
  last. The overlay replaces the ground's base colour and roughness by its coverage, and tilts the
  normal towards the heightfield's normal plus the writers' normals, before lighting; the baked shadow
  and occlusion stay the ground's.

The timing file's counts add `overlay writers`, `levels drawn`, `levels waiting`, `texels` and
`draws`, and its `cpu:overlay update` item times the CPU side; the passes are timed as `overlay`.

### Roads

The roads are overlay writers (M5.7). The Vulkan flavour replaces `Geom/RoadCompiled.cpp` with
`Adapter/Roads.cpp`; the bodies both build (the tables, counting, bounds, chunk visibility, queue
insert and transform) moved unchanged into `Geom/RoadCompiledShared.inc`, which both include. The
template (`RoadCompiledTemplate.cpp`, its textures, blend, fade and priority) and the road renderer
stay retail's units; the world half empties the renderer's queue unread, so `RoadCompiled::draw`,
which only its walk reaches, stops.

- **Compiled roads.** `loadMesh` reads the file as retail's does into memory, keeps the chunk table,
  and puts the vertices (position, two UV sets, the edge alpha as coverage) and indices in the pool;
  each road is an overlay mesh in pieces of 1,536 indices, with one standard surface over the
  template's primary texture, blended by its alpha, roughness 0.85. Retail's second texture, mixed in
  at 1 - the blend factor (0.15), is not drawn: it is another colour texture, often the primary itself,
  which the standard surface's detail multiply would darken. Retail's distance fade-off is not native:
  roads draw at every distance. `roadsRender`, from the world half where retail's road pass was,
  places each road's writer by its transform, in retail's order (the template's priority, then the
  road's order), rebuilds the materials when a texture got an image (and invalidates the overlay), and
  switches the overlay with `sw(1700)` and `renderer.drawRoads`.
- **Static roads** (templates under `objects/roads/`). Blended by their base colour's alpha (opaque
  for the "noBlend" ones), their detail texture multiplied in, as retail's road shaders. A flat one
  (lod 0 at most 10 cm tall: the intersections) becomes an overlay mesh of its geom 0, lod 0 (the
  template's own pool geometry and part instances), and each placed StaticMesh a writer, after every
  compiled road (`staticRoadSync`, from the scene's sync in place of an instance); on Dalian Plant,
  FuShe Pass and Strike at Karkand every road template is flat, the concrete slabs of airstrips and
  pads included (0 m). A taller one would stay a scene instance as any static mesh, drawn where it
  stands (logged; no vanilla map checked has one).

`tools/rendvk/roads.txt` views Dalian Plant's reactor roads standing, from above at three heights,
after a 700 m jump, zoomed, and with `renderer.drawRoads` off and on.

### Froxel grid

Since M5.8 a view can be cut into cells for lists of bounded items (`Froxel/Froxel.h`,
`Shaders/froxel.slang`, `froxelbin.slang`; M5 decisions 6 and 16): 32 × 18 screen tiles by 48 depth
slices, spaced evenly in the logarithm of the view depth from the near plane to the view's range.
A list keeps, for each tile and each slice, a bit per item (its capacity / 32 words each). Each
frame its producer writes its items' bounds (oriented boxes) and their count on the GPU, in the
order it wants them walked; the binning pass projects each box's corners with the frame's camera
and sets the item's bit in the tiles its screen rectangle covers (all of them when a corner lies
before the near plane) and the slices its depths cover. A pixel finds its tile and slice and ANDs
their words: for one item that is exactly the cells its screen box covers, as a list per cell
binned by bounds would hold, without overflow and in the producer's order. The frame constants
carry the camera's grid (`FroxelGrid`); the overlay's frame has none. The decals are its first list
(4 KB of words per tile set at their 2,048, 160 KB with the slices); M6's clustered lights join it.

### Decals

Since M5.8 decals are boxes projected onto the surfaces inside them (`Decal/Decal.h`,
`Shaders/decal.slang`, `decalcull.slang`; M5 decisions 6 and 16). A decal has a box in its owner's
space (an instance's, one of its joints', or the world's), its y axis the one it projects along; a
colour texture with coverage in alpha and an optional normal map, read across the box's x and z; a
tint, an opacity, a roughness and metalness taken where it covers; angle and distance fades; and a
lifetime on the decals' clock. Up to 2,048 live; adding one more removes the oldest.

- **Changes only.** The CPU uploads a decal's record when it is added and the list of live decals,
  oldest first, when it changes. Each frame `decalcull.slang` (one workgroup of 1,024 threads)
  places every live decal with the GPU scene's transforms (its owner instance's, or the joint's),
  fades it by age and distance, tests its box against the view's planes and writes the kept ones,
  in the list's order (a prefix sum per chunk), as items with their bounds; the froxel grid bins them.
  A moving owner costs the CPU nothing. The CPU removes decals at the end of their lifetime and those
  whose owner instance is gone.
- **The surfaces.** A material takes decals unless it is blended (`material::State::decals`, the
  part flag `kPartDecals`); `meshShade` calls `applyDecals` on the surface's inputs after the
  instance's tint and before lighting, and so does `psGround` after the overlay. A pixel walks its
  cell's items oldest first, so newer decals lie over older ones: an attached decal applies only to
  its owner's pixels, a world decal to the ground and to instances flagged `worldDecals` (the static
  meshes); inside the box it fades with the angle between the surface's normal and the box's axis
  and towards the box's ends along it, replaces the base colour (texture times tint) by its
  coverage, takes roughness and metalness where it has them, and bends the normal by its map.
  No geometry is clipped.
- **The adapter** (`Adapter/Decals.{h,cpp}`). Retail's `DecalManager` and `DecalObject` keep their
  bookkeeping: the 2,048-record pool, each object's ring of 32 (64 for the ground's) and its static
  list, ids, ages and the time to live. `DecalObject::add`'s `BF2_REND_VK` arm keeps the quad's setup
  (its random rotation, size and atlas frame, drawn from the renderer's stream as before) and makes a
  native decal in place of the clipped geometry: a box around the quad, half as deep as it is wide
  for small decals and less for large ones (`min(size, 1 + 0.35 size)`), attached to the GPU scene
  instance of the first geometry up the owner's parent chain, and to its part's joint when the owner
  is a part of that geometry (a vehicle's turret); the ground's decal object makes world decals.
  The pool's `freeRecord` removes the record's decal and `resetPool` all of them, so retail's ring
  eviction, removal by id, `clear` and retirement by age drive the native decals. The template's
  colour is converted to linear; retail's fade distance and its start, the time to live and its
  fade-out share become the decal's fades; the angle fade ends at retail's 60° projection angle; the
  surface where a decal covers is rough (0.85) and not metallic. Add's drawn-last-frame test, and the
  visible flag retail's renderer cleared after its draw (which ages an unseen object's ring twice as
  fast), come from the GPU scene's visibility bits (`gpuscene::wasVisible`, the 2026-11-28 decision,
  first built here): the culling pass sets a bit per drawn row after its statistics, read back with
  them, so the answer is up to three frames old. The world half's frame call sits where retail drew
  its decals and switches them with the pass's switch (`sw(1696)`). Since M5.13 `DecalRenderer.cpp`
  is out of the flavour: `DecalManager` still holds its renderer by value, so `Adapter/Decals.cpp`
  defines the renderer's constructor and destructor without its effect and buffers, and
  `DecalManager`'s two calls into the draw (`renderDecals`, `collectDecals`) have Vulkan arms that do
  nothing (nothing reaches them).

The timing file's counts add `decals live`, its `cpu:decals` item times the CPU side, and the passes
are timed as `decal cull` and `froxel bin`. `tools/rendvk/decals.txt` fires bursts into the ground and
around the spawn on Dalian Plant and then waits through three minutes of the bots' fight.

### Particles

Since M5.9 particles are simulated, sorted and drawn on the GPU (`Particle/Particle.h`,
`Shaders/particlesim.slang`, `particle.slang`, `particledraw.slang`; M5 decisions 7 and 17). An
*emitter* is a description and an *instance* is one placed by its owner:

- **The emitter.** Spawning by a rate, by bursts (a time, a count, an interval, repeats) and by the
  distance its instance moves, for a duration after a delay (0: until stopped); the shape new
  particles start in (a point, an ellipsoid with a radius per axis, a box, a ring with an inner
  radius and an arc about z), a cone about a direction or outward from the shape's centre or axis,
  ranges of speed, lifetime, size, rotation, spin and colour (a random mix of two), a share of the
  instance's velocity, a speed curve over the emitter's duration and a prewarm (seconds of spawns at
  the first frame, aged and moved as they would have been); gravity, drag towards the wind's
  velocity times a share (the wind's direction at the speed its gusts travel, Wind), and quadratic
  drag beside it; curves over the life (colour, opacity, size, spin, gravity, drag),
  piecewise linear keys baked into 32 samples each; collision, bounce (with friction) or die, with
  the opaque depth and with the instance's plane, and holding to that plane; living in its
  instance's space (no collision); a texture with a grid of frames (over the life, at a rate, or one
  at random; no texture is a soft disc); and how it draws: a billboard, a velocity-aligned quad, a
  quad across the emitter's x and z axes (oriented), a ribbon through its particles in spawn order
  (over a grid of frames it shows the first, once along its length), or a GPU-scene mesh; a quad's
  pivot (the point it turns and sits about, in half sizes); lit (a share of the sun and the sky), emissive (cd/m² per unit of its
  colour), additive (0 to 1), with a volume (the corners' normals lean outward) and a softness.
- **The instance** has its transform (set when it moves; its velocity is the move over the frame),
  an optional plane, opacity, spawn, speed, size and time scales (the time scale slows its spawning
  and its particles' step alike), a velocity its owner may give instead of the move over the frame,
  and a layer. `stop` ends its spawning,
  `release` hands it over to be removed once finished (and stops one that spawns until stopped),
  `remove` takes it at once; `finished` is known from the emitter's settings: no more spawning, and
  the last spawn older than the longest life.
- **Rings.** Each instance reserves a run of the pool (65,536 particles of 64 bytes) of its
  emitter's capacity: given, or the rate (and the distance spawns at 60 m/s) times the longest life
  plus the bursts that overlap a life, with a tenth spare, at most 8,192. Each frame the CPU counts
  every live instance's spawns and uploads its record (176 bytes); new particles take the ring's
  next slots in spawn order, overwriting the oldest, each drawn from a hash of its ordinal (records
of 256 and 192 bytes since M5.10). 4,096
  instances and 2,048 emitters at most.
- **Simulation** (before the culling pass, `particle::update` from `scene::begin`): `csUpdate`, a
  workgroup per live instance walking its ring, ages, moves and collides the live particles; depth
  collisions reproject the particle with the last frame's camera, read the world's depth there
  (`scene::previousDepth`) and rebuild the surface and its normal from three samples, so they
  happen where the particle was on screen. `csEmit` then writes the new particles along the
  instance's path over the frame, each aged by its share of the frame.
- **Drawing.** During the culling pass the GPU scene calls the particles' quad writer
  (`gpuscene::setQuadWriter`): `csKeys` writes each live particle in the view (each ribbon segment,
  from a particle to the next ordinal) as a quad record and a depth key into the blended list,
  which is sorted with the transparent parts. The sort's draw pass makes each run of quad records
  one draw of up to 64 quads (`kQuadRun`), and the blended pipeline draws a quad's six corners
  through `particleCorner`: the corner for the draw mode (a ribbon's ends take the tangent from
  their neighbours, so segments meet), the frames, and the light at the corner, the sun with its
  visibility at the particle (a map over the ground: the terrain's baked lightmap, green, handed
  over by the terrain adapter each frame until M6's cascades) and the sky's irradiance along the
  corner's normal leaning outward by the volume, times the colour and its curves, plus the emission.
  The fragment stage blends two frames (or draws the soft disc), fades the particle over its
  softness into the world's depth and towards the near plane, and writes it premultiplied through
  the air hook, an additive one with alpha 0. Mesh particles are rows of a transient stream that
  lists every mesh emitter's variant (8,192 rows), turned about an axis of their own, their colour
  the tint and their opacity the instance's (below 1 the GPU scene sorts them as blended).
- **Pass-through heights (M5.11).** The depth collisions ignore a point of the depth within 5 cm of
  one of up to eight heights (`setPassThroughHeights`): the water's, which stamps its depth, so
  debris sinks through it rather than bouncing on it. Particles held to a plane keep their plane.
- **The overlay.** An instance in the overlay layer is keyed into a second blended list, sorted and
  drawn after the overlay bucket's parts with the overlay's frame constants, not softened. Mesh
  particles draw in the world.
- **The world's depth during the blended draws.** The scene depth is sampled since M5.9: before the
  transparent bucket the world half calls `scene::readDepth`, which ends the scene pass and opens
  it again with the depth read-only (`gfx::DepthAttachment::readOnly`; a sampled depth target rests
  in the read-only depth layout), and the overlay draws over a depth target of its own
  (`scene::overlay`, a pass of its own), so the world's depth survives the frame for the next
  frame's collisions. The timing file names the passes `scene`, `scene blended` and `scene overlay`.

The timing file's counts add `particles instances`, `ring slots`, `spawned`, and, read back up to
three frames late, `alive`, `keys`, `overlay keys`, `mesh rows` and `mesh dropped`; its
`cpu:particles` item times the CPU side and the passes are timed as `particle update`, `particle
emit`, `particle keys`, `particle keys overlay` and `particle mesh rows`.
`BF2_REND_VK_PARTICLE_DEBUG=1` draws every particle quad opaque magenta, `2` turns the softening off
(until M5.14). With
`BF2_REND_VK_PARTICLE_TEST=<n>` the scene places a row of test emitters ahead of the camera, every
spawn times n (`Scene/ParticleTest.h`); `tools/rendvk/particles.txt` views it on Dalian Plant.

**The vanilla effects** (M5.10, M5 decisions 18 to 20) go through the particles' adapter,
`Adapter/Particles.{h,cpp}`. Retail's `ParticleSystemManager` stays registered for its settings,
console rows and template registries (the engine creates and fills the templates through it); in
the Vulkan build its instance calls (create, remove, release all, update, pause, the instance list,
the quality setting, the level's unload) forward to the adapter (`BF2_REND_VK` arms in
`Geom/ParticleSystem/ParticleSystemManager.cpp`), so retail's instances, pools and CPU simulation
never run, and template textures load by name, not into retail's particle atlas
(`ParticleTemplateResources.h`). Since M5.13 those instances, pools and renderers are not compiled
in the Vulkan build (the instance `.inl` files, the renderers' construction, draw and release, the
frame begin and end): the manager's `onPathDraw` logs once if anything calls it, the templates' two
collect callbacks stop with a log line (only retail's instances call them), and the decals' random
stream (`rendererRandomRaw`) keeps retail's seed without the particles drawing from it.

- **The conversion**, once per template at its first instance: spawning (rate, bursts, the emit
  speed graph over the emission time as the speed curve, prewarm), the emitter shape (retail's
  standard as an ellipsoid, its radial ones as rings leaving outward or along the emit direction,
  its box), the random ranges (a distribution's value to variation, an exponential to three times
  its mean, a normal to two deviations), forces (gravity, linear and quadratic air resistance, the
  wind's share), the cubic graphs sampled into curve keys, collision, texture frames, light (the
  light factor blends the unlit colour, which shines as a sunlit white surface, into the lit one;
  additive systems are unlit), colours as linear (a gamma of 2.2 up to 1, overbright above it as a
  multiplier; chosen by eye), sprite size as retail's half side, and the draw mode: sprites as
  billboards or velocity-aligned quads, trails as ribbons, non-screen-aligned systems as oriented
  quads, alpha-blended mesh particles as GPU-scene meshes (the `.bundledMesh` loaded a second time
  as a bundled template, `rendvk.meshparticle.<name>`) and additive ones as emissive
  velocity-aligned quads.
- **The instances.** One class answers every `IParticleSystemInstance` slot the engine calls, over a
  native instance it places each update from its owner's visual transform (or its parent's matrix),
  with the owner's velocity, time scale and the first-person layer; emitting, finished, the gas
  cloud's radius and the effect controller's count of emitters playing are known on the CPU from
  the template's settings. Systems that emit systems (type 3) move their carriers on the CPU, each
  owning a native instance of its child template. A template above the effects quality does not
  start.
- **Not converted:** a start age (`EffectBundle::setStartAgeForAllEffects`, logged once), single
  spawns, the light map intensity offset, alpha cull, draw order, emit priority and pool pressure,
  the distance tiers and near culling, plane history, the per-axis cone (one cone of the larger
  angle), the rotation graph's hold on the flipbook, emission stopping when unseen, the trails'
  texture scroll and plane count, the random-start-frame setting, the first-person field of view (overlay
  particles draw with the overlay's), and retail's correlation of size with speed.

The timing file adds `particles adapter instances`, `removed` (handed over, waiting for their
particles to go) and `emitters` (converted templates); the level's unload logs what the native
particles have left.

### Water

Since M5.11 water is native (`Water/Water.h`, `Shaders/water.slang`, `waterscene.slang`,
`watersim.slang`; M5 decision 8 as amended):

- **The waves.** One simulation per level: a Phillips spectrum from the wind's speed and direction,
  scaled so its mean square slope is Cox and Munk's for that wind (0.003 + 0.00512 U), split into
  three bands simulated on 128 x 128 grids over squares of 257, 37.3 and 5.9 m (ratios that do not
  tile together; each band ends where the next grid's waves are six of its fundamental's wavelength).
  The initial spectrum is made on the CPU (deterministic, `water: spectrum:` line) when the wind
  changes. Each frame that draws water, `csRows` (a workgroup per row of every cascade) turns it into
  the spectrum at the water's time, frequencies rounded to whole turns over 1024 s so the waves loop
  seamlessly, as three complex fields packing six real ones (the slopes and the horizontal
  displacement's derivatives) and runs the inverse FFT along x (Stockham radix 2 in shared memory);
  `csColumns`, per cascade, the FFT along z and the cascade's RGBA16F texture: the slope along x and z,
  their mean square and the foam where the displaced surface would fold (its Jacobian below 0.6, full
  0.5 below); `csMips`, per cascade, its mips as box means, so a mip holds the mean slope and the mean
  square slope over its area. Nothing is displaced: the surface stays at its height, which swimming,
  boats and particles use. The waves' clock is the frame's (`water::advance`), held by
  `BF2_REND_VK_WIND_TIME` like the wind's. The slope variance the finest grid cannot resolve is kept
  and added at the surface.
- **The surface** is the material model `water surface` (`gpu::WaterSurface`, `Water/Blocks.h`):
  absorption and scattering per channel (per metre), the weight of each cascade (`weightsForSize`: a
  cascade at most half the body's size is full, one larger than the body absent), a roughness
  without waves, foam strength, shore fade and shore foam, foam colour and roughness. At a point
  (`shadeWater`): the cascades sampled with their mips and weighted give the normal from the mean
  slope; the slopes' variance in the filtered area, with the unresolved variance times the finest
  weight, widens the lobe (GGX alpha squared grows by it), so distant water turns rough instead of
  sparkling. The reflection is `shade()` with no diffuse colour and water's reflectance of 0.02
  (`SurfaceInputs.reflectance`, below): the sun's highlight from the shared BRDF, the sun scaled by its
  visibility (an instance's baked shadow, or the ground's sun map the terrain hands over, as the
  particles take it), and the environment's prefiltered reflection. Below: the scene's point at the
  pixel, rebuilt from the depth read in place, gives the path d through the water and the depth h
  under the surface; the scene behind is multiplied by (1 - E) exp(-c (d + h)) per channel (E the
  specular lobe's directional albedo, c the extinction; h for the light's way down to the bed), and
  the water adds the sun's and the sky's light scattered isotropically back along the path, dimmed
  on its way down. A ray that meets nothing behind crosses 10 km. Foam where the waves fold and
  within the shore foam's depth is a rough white diffuse surface over it; within the shore fade's
  depth the whole surface fades out. The air's water form (`airWater`, `frame.slang`) takes the
  radiance and the transmittance and returns them unchanged until M6.
- **The pass** (`water::draw`, from the world half where retail flushed its water queue, after the
  opaque scene and the sky, before the blended draws): the scene pass reopens with its depth
  read-only (`scene::readDepth`); the water bins of the GPU scene (Bucket::water) and the sea are
  shaded with dual-source blending (one plus the scene times the second output), testing the depth
  without writing it; then the pass reopens with depth writable (`scene::writeDepth`, pass `scene
  water depth`) and the same geometry draws depth alone (Bucket::waterDepth and the sea's depth
  pipeline), and the pass goes back to read-only for the blended draws, which then test against the
  water. No sort and no depth during the shading is right only for horizontal surfaces over an
  opaque bed; a waterfall is not supported, and a transparent mesh under the surface fails the depth
  stamp and does not show through. The material system's passes `scene water` (its own blend) and
  `scene water depth` (colour not written) are registered by the scene. A surface the camera is
  below is not drawn (its vertex stage moves it out of view), so from under water the scene shows
  untinted.
- **Bodies.** Any horizontal mesh whose material is a water surface is a water bin of the GPU scene
  (GPU scene above). The sea is a fan of 64 triangles around the point under the camera at the sea's
  height, out past the view's range (`water::setSea`), drawn by the pass's own pipelines. Each body's
  height is published (`water::addBody`), and the sea's: the particles' depth collisions pass through
  points within 5 cm of any of them (`particle::setPassThroughHeights`, at most 8), so debris sinks.
  The simulation runs in a frame whose camera is above the sea or that has water bins with
  instances, and is skipped otherwise.
- **The import** (`Import/Water.{h,cpp}`, retail layer). The terrain's per-frame water step
  (`Terrain::updateWaterConstants`) converts `Water.con`'s settings when they change: the wind
  blows along the scroll (u along x, v along z) at 2.5 + 6 |scroll| + speed / 50 m/s (3 to 12;
  Water.con's give 4 to 9); the water colour, made linear, is deep water's reflectance per channel,
  setting the single-scattering albedo (5 times it, at most 0.9) and, with a clarity of 0.12 per
  metre for the clearest channel, the extinction (times the square root of the clearest channel's
  reflectance over this one's, at most 6), so shallows take the deep water's hue. The specular colour
  and power, the normal map and the fog are not used. The sea is placed at the cluster's sea-water
  level wherever the terrain draws its water (`m_flag35A`). Water templates (`m_isWater`) import every
  material as a water surface with the weights of the body's size, the square root of its lod 0's
  area seen from above (`StaticTemplate::waterSize`); each placed one publishes its transform's
  height. When the settings change, the sea's and every water template's surfaces are rebuilt
  (`retail::refresh`).

The timing file names the passes `water rows`, `water columns`, `water mips` and the span `water
surface` (inside `scene blended`) and the pass `scene water depth`, with the counts `water drawn`,
`water sea` and `water bodies` and the CPU item `cpu:water`. The held views of `tools/rendvk/dalian.txt`
(Dalian Plant's sea, shallows and shore), `fushe.txt` (the river steps and the pool), `karkand.txt`
(the canal and the bay) and `water-particles.txt` (the particles' test row on the shallows) view it,
with the time held; `water-motion.txt` captures the sea a frame apart with it running.
`BF2_REND_VK_WATER_DEBUG=1` leaves the ground's sun map out (until M5.14). Known: the ground's map is
the shadow on the ground, so over deep water it is the bed's: under Dalian Plant's cliffs the sun's
glitter ends at the shadow the cliffs cast on the sea floor 70 m down, though the surface is in sun.
M6's cascades give the visibility at the surface itself.

### Sky

Since M2.10 the sky dome draws into the scene where retail draws it, after the world queues and the
roads. `SkyDome::onRenderPathNotification` moved unchanged into `Geom/SkyDomeDraw.inc`; the Vulkan
version (`Code/RendVk/Sky/SkyDomeDraw.inc`) makes the D3D9 body's choices: the technique becomes a
mode of `Shaders/sky.slang` (no clouds, one or two cloud layers, the lit variants, under water),
and the cloud offsets, lerp factors, fade distances and lighting go into the shader's record
(`sky::Frame`, `Sky/Sky.h`). The dome is the sky template's static-mesh pool geometry, placed as
retail places it (its rotation, scale and position, then the camera's rotation only) and projected
with the scene's projection. Depth is the one deliberate change: retail projects the dome with a
far plane of 2500 and tests it against the world's depth; here it sits on the far plane (depth 0 in
reverse-Z), tested and not written, so it fills exactly the pixels the world left empty. The sun
flare (`drawFlare` passes 1 and 2, with its occlusion query) is a glare sprite since M6.9 (Glare
sprites below).

### Material system

Since M3.3 the renderer has its own material system (`Code/RendVk/Material/`), the one the M3
imports fill (decision of 2026-11-27); since M3.5 static meshes draw through it (Queue and
materials, Retail import above), as do the material spheres (M3.4).

- **Shading models** are registered, not listed in the system: a model has a name, a parameter
  block of fixed size and, per pass, a shader module with its entry points
  (`material::registerModel`, `addEntry`). The native models register themselves; a model the
  retail layer owns registers itself the same way, so no native code knows it. M3.3 has one model,
  the **standard surface** (`Material/Standard.h`): base colour, a tangent-space normal map, an
  ORM texture (occlusion, roughness and metalness in red, green and blue) with a roughness range,
  a metalness factor and an occlusion strength, an optional detail map (colour and normal) on a
  texture coordinate set and transform of its own, and an alpha mode. An absent texture takes its
  neutral value. Since M3.10 the **terrain surface** (`Material/TerrainSurface.h`) is the second
  native model: up to eight layers, each a surface of its own (colour, normal map, roughness),
  top-mapped or triplanar in world units, blended by weights over a macro colour; the weights'
  remainder is neutral; each layer fades between two view distances to far values of its own (a
  colour and a roughness, by default its colour texture's mean, read from its last mip, and its
  roughness, M4.3); and up to two variation terms (a tiling texture's channel, scaled by a strength
  map) modulate the colour. Since M4.3 its maps are world-space textures, each with its own origin
  and texel spacing (`terrain::Map`, `gpu::TerrainMap`), all optional: the macro colour, the
  weights (a 2D array with a table naming each layer's slice and channel), the strengths and a baked
  map whose channels give the shadow and occlusion inputs. It takes a world position and a normal,
  so any terrain geometry draws it, and returns the shadow input beside the `SurfaceInputs`. Its
  block is a surface block followed by the eight layer blocks. Its pipelines belong to the geometry
  that draws it, so it registers no pass entries.
- **Blocks are written once.** `Material/Blocks.h` declares each model's block in the subset C++
  and Slang read alike: structs of 16-byte rows (`float4`, `uint4`, `int4`) and integer constants.
  C++ includes it directly; `Shaders/material.slang` includes it into its module (slangc runs with
  `-I Code/RendVk`, and the depfile tracks it). No generator and no reflection step.
- **Instances are persistent.** `material::create` copies a block into the material buffer, one
  storage buffer in the bindless table addressed in 16-byte rows, and returns a handle; a draw names
  the instance by its row address (`material::address`) and reads the buffer's index each frame
  (`material::buffer`). A CPU copy holds every block: changes are uploaded when the scene begins
  (`material::flush`), the buffer grows by doubling and is refilled from the copy, and it is made
  again from the copy when the device is (`prepare` and `release`, with the scene's). Freed rows
  are reused by the next instance of the same size; the upload waits for the frames in flight, so a
  changed block reaches the next frame drawn. The owner destroys an instance before the textures it
  names.
- **Pipelines** are made per model, pass and state (alpha mode and sidedness): opaque and cutout
  write depth, blended tests it and blends premultiplied alpha; back faces are culled unless the
  material is two-sided. Every combination is made when the system is prepared, with the scene's
  pipelines, or when an entry is added later; never at first draw. The scene registers its pass
  as `scene` (`scene::kMaterialPass`). Pipelines draw triangle lists; front faces are clockwise, the
  winding of the engine's left-handed world.
- **Linear space.** Colour textures are read through their sRGB views: since M3.3 every sampled
  texture of an 8-bit RGBA or BC1 to BC3 format that is not a target has a second view that decodes
  sRGB to linear before filtering (`gfx::TextureView::srgb`, `Device::descriptor(texture, view)`).
  A colour texture without one is refused, logged and drawn as absent; formats without an sRGB form
  (the 16-bit ones vanilla uses for many colour and detail maps) are expanded when they load
  (Textures above, M3.5).
- **Evaluation.** `Shaders/standard.slang` turns a block and a surface point (world position, vertex
  normal, an optional tangent with its sign, the main and detail texture coordinates) into the
  lighting's inputs (`SurfaceInputs` in `Shaders/material.slang`: linear base colour, alpha, world
  normal, roughness, metalness, occlusion, and whether the pixel is cut out). Without a tangent the
  frame comes from screen derivatives, normalised like a vertex frame. Detail normals are reoriented
  onto the base normal. Normal maps have +y along increasing v.
- **The check.** When the system is first prepared it draws four standard-surface cases into float
  targets with the model's pipelines and reads them back (`Material/Check.cpp`,
  `Shaders/materialcheck.slang`): every texture and factor, the uv transforms and sampler picking
  one texel of 2x2 textures, cutout, blending, the derivative frame, a detail normal alone, and the
  texture coordinate sets. It compares them with the formulas evaluated in C++ and aborts the client
  on a difference, since C++ and the shaders would then disagree on the blocks. It logs
  `[rend-vk] material: check: 4 standard-surface cases evaluate on the GPU as expected`.
- Since M3.11 the standard surface has options: the alpha from the base colour's brightness
  (`alphaFromBrightness`, for content whose alpha holds something else; since 2026-12-02 also
  times the detail colour's alpha, `alphaTimesDetail`) and animated main texture
  coordinates (`animationSet`, GPU scene above). Since 2026-12-01 it also has a **mask** (`mask`):
  a smoothness channel, the base colour's, the detail colour's or the normal map's alpha, that
  moves the roughness (in place of the ORM texture's green) and the specular occlusion together
  between their values at 0 and 1 (`roughness`, `specularOcclusion`); with the base colour's alpha
  the alpha is the factor's. It replaces M3.11's `roughnessFromBaseAlpha`. They live in the block's
  `params.z`. Every model gives the lighting a **specular occlusion** (`SurfaceInputs.specularOcclusion`,
  1 for none): the share of its reflection a surface's small-scale geometry leaves visible (grass,
  leaves among leaves, fabric, porous surfaces); the foliage, terrain and retail-layers blocks carry
  their own.
- Since M5.4 the **foliage surface** (`Material/Foliage.h`, `Shaders/foliage.slang`) is the third
  native model, for leaves, scattered vegetation and other thin, cut-out plant content (M5 decision
  13): base colour, a normal map, roughness and occlusion from an ORM texture (blue not read: a
  dielectric), an alpha mode (cut out by default), and diffuse transmission: a colour (times the
  base colour, at most 1) and a strength (times an optional mask in red), the share of the diffuse
  light transmitted rather than reflected, so reflected plus transmitted never exceeds the base
  colour. It is two-sided by default, the back face shading with its normal reversed, unless the
  geometry's normals are volume normals (`volumeNormals`, M5.5: a tree crown's, pointing out from
  its centre): then both faces take the vertex normal for the diffuse terms and the transmission
  (`SurfaceInputs.volumeNormal`), so a crown shades as one volume, and the card's face as seen,
  bent by the normal map, for the reflection, so highlights break up leaf by leaf rather than
  spreading over the crown as over one smooth ball. Its occlusion
  is the ORM texture's times the vertex's (the geometry's `foliage` attribute, GPU scene above)
  by strengths of their own. The block keeps a forward-scattering lobe's strength and exponent for
  M7, unread. A cut-out instance with a base colour texture queues it for coverage-preserving
  mips at its cutoff (Textures above). Its scene entries are `Shaders/foliagescene.slang` (scene,
  cut-out prepass and shading after it) and `foliageblended.slang` (the blended pipeline's
  function), registered by `gpuscene::prepare`. The check draws four foliage cases after the
  standard ones (every texture with a vertex occlusion, cut out, blended with a clamped strength, a
  back face) and logs `[rend-vk] material: check: 4 standard-surface and 4 foliage-surface cases
  evaluate on the GPU as expected`.
- Since M5.11 the **water surface** (`Water/Water.h`, Water above) is the fourth native model. It has
  no scene-pass entry: its entries are for the water pass (`scene water`, `scene water depth`), and a
  part whose model has a `scene water` entry is binned for that pass (`material::hasEntry`). A pass
  may blend its own way (`PassDesc::ownBlend`, the water's dual-source blend) instead of by the alpha
  mode. `SurfaceInputs.reflectance` is the dielectric reflectance at normal incidence that `shade()`
  uses (`kDielectricF0`, 0.04, for every surface but water's 0.02).
- New content's material file format is not decided (M3.3 notes); `standard::Desc` is what one would
  fill.

### Lighting

Since M3.4 the renderer has its own lighting (`Code/RendVk/Light/`, `Shaders/lighting.slang`); the
material spheres show it, and static meshes draw through it since M3.5.

- **Units.** Illuminance in lux, luminance in cd/m2, linear Rec. 709. Every lit pass writes
  luminance times the exposure (pre-exposure), so the RGBA16F scene holds values near 1. The
  exposure is manual, saturation-based: EV100 14.5 (15 until M6.10) unless `BF2_REND_VK_EV100` or
  `renderer.ev100` sets it. The tonemap is AgX with a look, then sRGB encoding (`Shaders/post.slang`
  since M6.10; Post-production and the tonemap below). The frame's light is one block,
  `LightFrame` (`Light/Blocks.h`, shared with Slang like the material blocks), at the end of the
  frame constants: the sun's direction and illuminance, the exposure, the environment's intensity
  and its textures.
- **The model.** `shade()` turns a shading model's `SurfaceInputs` into pre-exposed radiance: Lambert
  diffuse and a GGX lobe (height-correlated Smith visibility, Schlick Fresnel), metal/roughness with
  a dielectric reflectance of 0.04 and roughness clamped to 0.045; the sun times the shadow input;
  the environment's diffuse light from nine SH coefficients and its specular light from a
  prefiltered cube with Karis's split sum, with the multiple-scattering energy a single lobe loses
  added back (Fdez-Aguera), times the occlusion input and the specular occlusion derived from it
  and the surface's own (`SurfaceInputs.specularOcclusion`, absorbed: the diffuse does not gain it),
  the specular also faded where the normal map bends the reflection below the geometric surface
  (`SurfaceInputs.geometricNormal`, Russell's horizon occlusion); a surface with a volume normal
  takes its diffuse terms and transmission about it and its specular about its own normal;
  and, since M3.5, diffuse irradiance computed ahead of time (`LightInputs.irradiance`, lux), added
  as a Lambert term (a mesh's baked light). Since M5.4 a thin surface transmits
  (`SurfaceInputs.transmission`, 0 for every other model): the sun times the shadow input and the
  environment's diffuse light times the occlusion, both about the reversed normal, leave the front
  as a Lambert term times the transmission. Baked light is not transmitted.
- **The environment** is a cube of the sky captured when what draws the sky changes. The source
  (today the dome, `Sky/Sky.cpp`) offers itself every frame with a key (`light::offer`); a new key
  is captured at the end of that frame's scene (`light::update`, from `scene::end`): the source
  draws each of five mip levels of each face itself, in its own units, and the cube is prefiltered
  (128, six levels, perceptual roughness linear in the level) and projected onto SH
  (`Shaders/environment.slang`). The environment's intensity gives the luminance of one stored unit,
  so a physical sky (M7) replaces the dome without changing the lighting. The DFG table is made at
  start-up. Retail's environment maps are not loaded (decisions).
- **The retail layer's conversion** (`Scene/SceneLight.cpp`): the sun is the level's
  `Lightmanager.sunColor` times 80,000 lux. Since M6.10 the dome's intensity keeps the level's own
  balance of sky and sun: a white floor lit by the sky alone is 0.62 times the level's
  `Lightmanager.skyColor` over its `sunColor` (by luminance) as bright as the floor facing the sun.
  The dome's brightness straight up is read back from the SH of the first capture after a level
  load (`light::skyUp`) and kept until the next. The dome's textures are painted, not measured
  (Daqing's overcast dome is a quarter as bright as Karkand's), so they set the sky light's colour
  and direction, not its strength. 0.62 keeps the four tuned maps' sky light on average. Until the
  read-back, and always for the display colours (the fog, the flare: `LightFrame.exposure.w`), one
  unit is 0.2 times the sun's luminance. `BF2_REND_VK_SUN_LUX`, `BF2_REND_VK_SKY_BALANCE` and
  `BF2_REND_VK_SKY_RATIO` override them for tuning (`scene::retailLux` gives the lux scale to the
  retail imports). The clear colour
  is a display value whose 1 becomes the luminance of a white diffuser in the sun. Since M3.10 the
  terrain is lit by this light too; the terrain's own sun and GI colours and the frame constants
  that carried them are gone.
- **The check.** At every start `Light/Check.cpp` shades known cases on the GPU (white furnace, a
  sky over a black ground, the sun on known materials, the DFG table) against references in C++ and
  aborts the client on a difference; since M5.4 thin surfaces are among the furnace's and the sun's
  cases, lit from the front and from behind. It logs `[rend-vk] light: check: the white furnace, a
  sky over a black ground, the sun on 10 materials (thin ones lit from behind among them) and the
  DFG table match their references`.
- **Material spheres.** `BF2_REND_VK_SPHERES=1` draws two rows of standard-surface spheres five
  metres in front of the camera, a white dielectric and gold at roughness 0 to 1, lit by the frame's
  light. Since M5.4 a test plant stands on either side, following the camera: three crossed cut-out
  leaf cards with the foliage surface, drawn through the GPU scene with wind weights rising with
  height and a vertex occlusion darker at the root, its leaf texture's box-filtered mips kept
  covered by the coverage step (`tools/rendvk/foliage.txt` captures it).
- **Wind** (M5.4, `Wind/Wind.h`, `Shaders/wind.slang`). One wind over the world from native
  settings (retail's `WindManager` is not read): a direction, a strength that multiplies the vertex
  weights, gusts (a smooth value noise over x and z, some tens of metres across, travelling with the
  wind), a sway and a flutter. The frame constants carry this frame's state and the last frame's,
  for motion vectors. A geometry with the `foliage` attribute bends in the shared vertex pull, so
  every pass that draws it sways alike: the vertex leans along the wind about its instance's origin
  by its bend weight, pulled back to its distance from the origin so it does not stretch, and
  flutters along its normal by its flutter weight; the phase is a hash of the instance's place on
  the ground (since M5.6; of its index before, which a transient stream's rows change). Normals are
  not bent. The sway runs at 0.4 Hz and the flutter at 1 Hz (3 Hz until 2026-12-02: whole leaf cards
  shook, and temporal anti-aliasing lost their history; see the M6 notes). The time runs on the
  steady clock, wrapped every 4096 s. `BF2_REND_VK_WIND=off` or
  `<strength>,<degrees>,<gusts>,<sway>[,<sway Hz>,<flutter Hz>]` overrides the settings;
  `BF2_REND_VK_WIND_TIME=<s>` holds the time still, for captures that must repeat, and
  `BF2_REND_VK_WIND_STEP=<s>` advances it by that much each frame instead of by the clock, so frames
  slowed by captures move as frames at a steady rate do.

### Motion vectors and anti-aliasing

Since M6.4 (`Scene/AntiAliasing.{h,cpp}`, `Shaders/temporal.slang`, `Shaders/smaa.slang`,
`Shaders/sharpen.slang`; M6 decision 1). The setting is the console row `renderer.antiAliasing`:
`off` (the default), `smaa`, `smaa-t2x` or `temporal`; `BF2_REND_VK_ANTI_ALIASING` sets the one a
run starts with. It is applied when the next scene begins. `renderer.sharpen` (0 to 1, 0.5 by
default) sets the sharpening after the two temporal settings. The video options map onto both in
M6.12.

- **The scene's targets.** Every scene pass binds three colour targets (`Scene.h`): the colour, the
  motion (RG16F) and the mask (R8), both cleared to 0 when the scene begins. Only the water's
  shading binds the colour alone (`scene::shadeWater`), since its dual-source blend writes one
  target. A pipeline gets the three from `scene::describeTargets`. A material pass names each
  target's use (`material::TargetUse`: shaded by the alpha mode, written plain, or not written).
  The motion is written plain by every opaque surface in the shading pass but not by the cut-out
  prepass. The mask is kept at its largest by the blended pipeline and written by the water's depth
  pass. An output struct that skips a target gives each field its `[[vk::location]]`: Slang numbers
  the outputs in order whatever their `SV_Target` says (M6.4 notes). The device needs `independentBlend`.
- **Motion.** The frame constants carry the last frame's world-to-clip matrix without its jitter
  (`previousViewProjection`) and, in the two temporal settings, the jitter in texture coordinates
  and the dither's offset (`frame.slang`). `sceneMotion` gives the motion an opaque surface writes: its place in
  this frame's image less its place in the last frame's, both without their jitter, in texture
  coordinates. A point that was behind the last frame's camera gets a motion that leaves the image.
  Meshes place each vertex again with the instance's previous transform (instance record byte 48),
  its joints' (data rows 3 to 5 of each joint) and the last frame's wind (`meshPreviousClip`). The
  scatter's and particles' stream instances carry their own previous transforms. A model's
  `vsDepth` leaves this out, for the cut-out prepass and the impostors' bake. Impostors place their
  per-pixel point with the previous transform. The ground, the water and the debug grid do not
  move, so their motion is the camera's. The sky dome keeps its last matrix (`Sky.cpp`). The
  first-person overlay takes its own last view.
- **Continuity.** A frame continues the last one (`scene::hasPreviousFrame`) when the last frame
  drew the scene no more than 0.25 s before and the camera moved less than 50 m. Otherwise its
  previous matrices are its own and the history is dropped. So it is after a menu, a load, a resize
  or a jump of the scripted camera.
- **Mask.** A blended draw writes its coverage (premultiplied alpha). An additive particle, which
  covers nothing, writes its brightest channel instead. The water's depth pass writes 0.5, for its
  waves and for what is seen through it.
- **Temporal.** The scene's projection moves by a sub-pixel jitter each frame (the Halton (2, 3)
  sequence's first 8 points). It is applied to the frame constants' matrix of the scene and the
  overlay, and by `scene::applyJitter` to the sky dome's own; shadow views (M6.5) get none. After
  the scene, one fullscreen pass resolves into one of two RGBA16F histories, and the tonemap reads
  it. It works in YCoCg on colours compressed by c / (1 + luma) and writes linear HDR. The current
  frame is filtered onto the unjittered pixel centre (a Gaussian over the 3x3 neighbourhood's
  unjittered places, exp(-3 d²) at d pixels; narrower than the usual Blackman-Harris fit, 2.29, for
  the textures' detail). The motion is taken from the neighbourhood's longest. The history is read
  with a five-tap Catmull-Rom filter at the pixel less the motion, then clipped towards the centre
  of the neighbourhood's variance box (one standard deviation, inside its bounds). This frame's
  weight is 0.1 where the history is read at its pixels' centres, rising to 0.2 where it is read
  halfway between them (each read between pixels softens it), and to 0.7 where the mask is full. While it is on, the dithered fades move
  their pattern each frame, so the history blends them. Surface textures sample with a mip bias of
  -0.5: samplers made with `SamplerDesc::detailBias` (the standard, foliage and terrain layer
  samplers and the decals') take the device's detail bias, and `Device::setDetailBias` waits for the
  GPU and replaces them in place.
- **SMAA.** The reference implementation (`External/smaa`, MIT, vendored unmodified with its area
  and search textures), with the bindless table as its porting functions and the ultra preset. The
  tonemap writes into a target in the swapchain's format. Luma edge detection reads it
  gamma-encoded, with predicated thresholding: the reference's gather hook reads the scene's depth
  as 0.2 ln(distance), so a jump of about 5 % in distance lowers the threshold there (0.06) and
  elsewhere it is raised (0.1), which keeps SMAA off the textures. The first-person overlay has a
  depth of its own, so its edges are found at the raised threshold. The blend weights come from the
  precomputed textures. The neighbourhood blending reads the target through its sRGB view, blends
  in linear and writes the swapchain encoded again. Edges and weights are cleared; the stencil mask
  of the reference's sample is not used.
- **SMAA T2x.** SMAA on a scene jittered by a quarter pixel diagonally, each way in turn, with the
  reference's subsample indices for each (`kT2xPhases`; the table's camera jitter read as the
  image's offset, which the captures favoured, M6.4 notes). The neighbourhood blending writes one of
  two results with the motion's length in its alpha (`SMAA_REPROJECTION`), and the reference's
  resolve blends it with the last one's, reprojected, by up to half, less where their motions
  differ. Where the mask is set, it takes this frame's alone. The dithered fades alternate between
  two patterns, so the resolve blends them. No mip bias.
- **Sharpening.** After `temporal` and `smaa-t2x`, the tonemapped image (or the T2x resolve) goes
  through a target of its own into the robust contrast-adaptive sharpening of AMD FidelityFX
  Super Resolution 1 (RCAS, MIT, written again in `sharpen.slang` with its notice), scaled by
  `renderer.sharpen`. Off and SMAA are not sharpened.

`tools/rendvk/antialiasing.txt` captures each setting on the plant's edges, a crane, the tree stand,
the long shallow view's fades (with temporal also unsharpened), a walk and a turn captured while
moving, and a cut for each setting with a history.

### Depth views

Since M6.5 (`Scene/DepthViews.{h,cpp}`, M4 decision 7, M5 decisions 10 and 14) the scene draws into
views other than the camera's: depth only, for the sun's cascades (M6.6). A depth view is a
`scene::View` of its own (orthographic or perspective, reverse-Z like the scene) and a D32F target
its owner made; the owner hands the frame's views over with `depthview::set` before the scene
begins, at most `scene::kMaxDepthViews` (8).

- **Culling.** `gpuscene::cull` runs the culling pass for the camera and then once per depth view
  (`gpuscene::DepthView`), each into its own draw buffers over the scene's shared bins. A view culls
  against its own frustum, but the range, the fade by size on screen and the level of detail are
  still measured from the camera with its projection and zoom: an instance has the same form in
  every view, so what casts a shadow is what is seen, and a view adds only what its frustum holds. Its
  `sizeScale` (smaller instances leave the view sooner) and `levelScale` (coarser levels sooner) are
  measured against the camera's. A view with `castersOnly` takes only the instances that cast
  shadows (`InstanceDesc::castsShadow`; the impostor bakes, the material spheres and the particle
  test scene do not). Blended parts are not drawn into depth views; nor are parts whose model has no
  entry for the depth view pass (`scene::kDepthViewPass`), logged once per model (`model ... has no
  depth view entry`), which is the water's case. The camera's blended list, its sort, the quads and
  the visibility bits are the camera's alone.
- **The pass.** Each model whose surfaces cast gives an entry for `kDepthViewPass`: a depth target
  alone. The standard, foliage and static-layers surfaces use their cut-out prepass's stages (the
  dither, then the alpha test), so cut-out leaves and grass are tested and fading instances keep
  their dither; the impostor surface writes the depth of the point its views give where their
  coverage passes (an orthographic view's quad faces along its direction). A bin keeps its depth
  pipeline beside its scene pipeline (`gpuscene::drawDepth` draws the view's draws bin by bin).
- **The ground.** `ground::update` selects the quadtree for each depth view as well: the nodes in
  the view's frustum, split by their distance from the camera with the camera's ranges, so the
  ground's form in a view is the camera's where both see it; `ground::drawDepth` draws them with the
  ground's vertex stage alone, back faces culled.
- **The scatter** generates its plants around the camera in every direction out to its range
  (decision 14), so a view near the camera finds them, culled and drawn like any instance.
- **Order.** `scene::begin` hands the views to the GPU scene before its culling pass, selects the
  ground for them with the camera's, and draws one pass per view (named by the view) after the
  frame's other compute work, just before the scene pass opens. The views' frame constants
  (`scene::viewFrame`) carry the frame's light and wind, without jitter or motion, so foliage sways
  in them as in the camera's view.
- **Checks.** `BF2_REND_VK_DEPTH_TEST=<metres>[:down]` adds a test view when no owner set any:
  orthographic along the sun (straight down with `:down`, which also sees what the sun's own
  shadows hide), a square of that side (200 m under 10) around the camera, 2048² in a target of its
  own. `BF2_REND_VK_DEPTH_DEBUG=<view>[:<zoom>]` draws a view's depth (its middle 1 / zoom) as an
  inset at the lower right of the finished image: brighter the nearer it is to the view than the
  view's centre, shaded by the depth's slope, dark blue where nothing was drawn.
  `tools/rendvk/depth-views.txt` holds Dalian Plant's statics, vehicles, grass, tree stand and a
  spawn with both on; `depth-views-levels.txt` holds the same views looking straight down with every
  chain's coarse levels near the camera (`BF2_REND_VK_LEVEL_PIXELS`), for the impostors, the
  vehicles and the soldiers. A timing run of `depth-views` gives the view's cost (the pass `depth
  view test`, `cull depth view`, `ground select depth view`); the timing file's `gpuscene depth *`
  counts sum the views' culling results.

### Sun shadows

Since M6.6 (`Shadow/Shadow.{h,cpp}`, `Shadow/Blocks.h`, `Shaders/shadow.slang`; M6 decision 2) the
sun casts through cascaded shadow maps near the camera and the receivers' baked visibility beyond.

- **Cascades.** The camera's view is split along its depth out to the reach by the practical scheme
  (a share of 0.8 logarithmic from 1 m, `BF2_REND_VK_SHADOW_SPLIT`); on Dalian Plant at high quality
  the splits fall at 13, 31, 73 and 200 m. Each cascade is an orthographic depth view (M6.5) along the
  sun around the bounding sphere of its slice, its radius rounded up to 12.5 cm and its centre snapped
  to whole texels in a basis across the sun that does not turn with the camera: a cascade holds still
  as the camera moves and turns, and changes size only with the field of view. Each reaches up the sun
  by the camera's range (at most 1.5 km) beyond its sphere, so the hills and tall statics outside a
  slice that shade it are drawn. Every caster goes in (statics, trees and their impostors, the
  scattered plants, the ground, bundled and skinned meshes), every frame, into the layers of one D32F
  array, through the depth views' passes (`shadow cascade 0` to `3`).
- **Quality** (`shadow::Quality`; `BF2_REND_VK_SHADOWS=off|low|medium|high` until M6.12 wires the
  video options): off (no cascades, the baked visibility everywhere, moving objects cast nothing), low
  3 cascades of 1024² to 150 m (12 MB), medium 4 of 1536² to 175 m (36 MB), high 4 of 2048² to 200 m
  (64 MB, the default).
- **The shadow function.** Every receiver of the sun calls `frame.slang`'s `sunVisibility(f, world,
  normal, pixel, baked)`, which `lighting.slang` takes as `LightInputs::shadow`: the meshes
  (`meshShade`, with their baked shadow times the instance's sun visibility as `baked`), the ground
  (its baked sun), the water (the instance's or the ground's), the first-person overlay (its meshes
  sit in the world: the overlay's frame constants carry the scene's cascades) and, through
  `sunVisibilityAt` (one comparison at the point), the particles' corners. It reads the finest
  cascade whose layer holds the point with room for its filter, moves the point along its geometric
  normal by 1.5 texels of that cascade, and filters with the sun's size: a blocker search (16
  gathers of 2 × 2 texels) over the widest penumbra an occluder within 20 m can cast gives the
  occluders' mean distance above the receiver (none found: lit; every texel one: shadowed), and the
  filter radius is the penumbra at that distance (the sun's angular radius, 0.27°, times it), kept
  between 1.5 texels and the search's radius (at most 12); where even the widest penumbra is under
  two texels (the far cascades) the search is skipped. Every tap compares against the receiver's
  plane at its own place (`shadowfilter.slang`'s `receiverSlope`, from the geometric normal, followed
  up to a slope of 4), so a slope does not shadow itself across a wide filter. Both use Vogel discs of
  16 taps (`kShadowDisc16`) turned by an interleaved-gradient noise per pixel, moved each frame under
  temporal anti-aliasing. Across the last 6 % of a layer the next cascade takes over: under temporal
  anti-aliasing each pixel reads one of the two, dithered by the band's share
  (`ShadowFrame::counts.y`), otherwise both are blended; over 15 m before the reach the baked
  visibility takes over. The rasterised side adds a slope bias
  (`scene::depthViewBiasSlope`, 1.5, `BF2_REND_VK_SHADOW_BIAS`) to every depth view pipeline.
- **The far mask** is each receiver's own baked visibility: the lightmaps' (the statics' green is
  the visibility alone, as retail's static shader applies the cosine itself), the instances' sun
  visibility where there is none (bundled meshes, trees, scattered plants, particles). The terrain's
  lightmaps carry the visibility times the cosine (M6.1): the retail import divides it out when it
  stitches them (`compose::Cosine`: each texel's green over the cosine between the sun and the primary
  heightmap's normal, at least 0.1), so the ground, its plants, the water and the particles that read
  the stitched map all get the visibility.
- **Checks.** `BF2_REND_VK_SHADOW_DEBUG=1` tints every surface by the cascade it reads (red, green,
  blue, yellow; untinted past the reach), in `air`; `BF2_REND_VK_DEPTH_DEBUG=<cascade>` shows a
  cascade's depth. `tools/rendvk/shadows.txt` holds Dalian Plant's views from the ground and the air,
  `shadows-cascades.txt` the same tinted, `shadows-spawned.txt` the first person under a roof and in
  the sun. A timing run of `shadows` gives the cascades' cost.

### Point lights

Since M6.7 (`Lights/Lights.{h,cpp}`, `Lights/Blocks.h`, `Shaders/locallight.slang`,
`Shaders/lightatlas.slang`, the GPU scene's local views; the retail side `Adapter/Lights.cpp`; M6
decision 3) every point and spot light lights every surface at runtime and casts a cube shadow.

- **The list.** Each frame the retail adapter hands over the light manager's lights
  (`lights::submit`); `lights::beginFrame` lists those near enough, 512 at most, nearest first: a
  baked-fallback light while its sphere reaches within 100 m of the camera, another within the
  quality's distance, and only if its sphere meets the view. They are uploaded from the CPU
  (`LocalLight`, 64 bytes) and binned into the camera's froxel grid as the decals are
  (`froxel::List`, one box around the light's sphere).
- **The model** (`lighting.slang`, `preparePoint`/`shadePoint`; `locallight.slang`): intensity in
  candela, inverse-square falloff bounded by the source's radius near it, windowed to zero at the
  range by `(1 - (d / range)^4)^2`; a smooth spot cone; the sun's Lambert and GGX lobe with its
  multiple-scattering compensation, the specular from the sphere's representative point (Karis) with
  its lobe normalised back; diffuse transmission on a thin surface's back face as for the sun.
- **The receivers.** Every surface walks its cell's lights through `frame.slang`'s `localLights`,
  which finds the cell through the scene camera's grid from the world position
  (`LocalLightFrame::cellFromWorld`), so the first-person overlay, whose frame constants carry the
  scene's block, is lit at its place in the world: the meshes (`meshShade`), the ground, the water
  (its reflection and its foam), and the particles' corners (`localLightsAt`, one shadow comparison
  each). A baked-fallback light is weighted at each point by `1 - bakedLightShare` (a fade from the
  point's distance to the camera, 90 to 100 m) and the surface's baked point light by
  `bakedLightShare`: the statics' lightmap red channel and, since M6.7, the terrain's
  (`TerrainSurface::bakedLight`, its lightmaps' red times the light manager's single-point colour,
  as the statics'). The impostors (far trees) take no local light.
- **Lit and unlit pipelines.** The light walk holds registers whether or not it runs: with it the
  lit surface shaders take 230 to 254 registers a thread on the RTX 2060, without it 161 to 168
  (`BF2_REND_VK_PIPELINE_STATS=1` logs every pipeline's statistics). So every lit material has a
  second pipeline without it: the passes `kUnlitPass` and `kCutoutShadeUnlitPass` (Scene.h), the
  entries `psMainUnlit`/`psShadeUnlit` (`meshShade`'s `localLit` false), and the ground's
  `psGroundUnlit` (dropped in M6.11 with the ground's unlit lists: with the frame constants in a
  uniform buffer it took more registers than the lit shader; every ground node draws lit). The
  culling pass tests each instance's box (`cull.slang`) against the listed lights' spheres
  (`lightreach.slang`, `scene::LightReach`; a baked-fallback light only within the fade distance of
  the camera): what none reaches goes to its bin's unlit twin (`BinRecord::unlit`, the same space
  and prepass; drawn in the camera's view only). Depth views, light faces, the
  first-person overlay, water and the blended draws keep the lit pipeline. In a daytime view almost
  nothing is lit, and the walk costs nothing there.
- **Shadows: local views.** A light's faces (a cube of six; one for a spot of 90° or less) are
  perspective views from the light, reverse-Z from 5 cm to its range, each a slot of a D32F atlas
  with a guard band (a sixteenth of the face on each side), the face's projection widened to cover
  it, so a filter of up to the guard band never leaves the slot. `gpuscene::setLocalViews` takes the
  frame's faces grouped by light; one dispatch (`cull.slang`, `csLocal`, "cull local views") tests
  every world caster against each light's sphere (leaving out up to four instances the light names:
  a lamp's fixture, a muzzle flash's carriers), takes its level of detail from its distance to the
  light with the face's pixel scale, with no fade and no crossfade, and then each face's frustum and
  mode, and writes its parts' draws, the face in the draw record's third word, into a run of each
  bin eight times the camera's space per atlas (overflow is counted and read back; the owner then
  draws its cached faces again). Each atlas is drawn in one pass: one indirect draw per bin with the
  model's `kLocalDepthPass` pipeline, whose vertex stage (`meshLocalClip`) projects by the draw's face
  and moves the result into the face's slot, with four clip distances keeping it there (the device
  needs `shaderClipDistance`). The ground is not drawn into the faces.
- **The cache.** An instance is settled once neither its transform nor a joint has changed for a
  second (`gpuscene::kSettleSeconds`; `kFlagSettled` on the GPU). A light with a cached shadow (the
  lamps, explosions, burning wrecks) holds its settled casters in slots of the cached atlas, drawn
  when it comes within 120 m (or when it starts), from a budget of first draws a frame, nearest
  first, or the whole ring after a camera cut; a lamp is listed only once all its faces are drawn.
  `gpuscene::takeCasterChanges` hands over the spheres of settled casters that started to move, were
  hidden, removed or changed, and of instances that settled; every drawn face such a sphere touches
  is drawn again. A light that only shrinks (a fading effect) keeps its cache.
- **Live faces.** A face that a mover (`gpuscene::movingCasters`) touches this frame gets a slot in
  the live atlas: the cached slot copied in (`lightatlas.slang`, a quad writing the depth texel for
  texel), the movers drawn over it. A light with a live shadow (muzzle flashes, backblasts) has no
  cache: all its faces are drawn into live slots each frame, every caster; so is a cached light whose
  cache is not ready. One budget of live slots a frame serves them in the lights' priority (the
  viewer's own muzzle flash, explosions, other flashes, lamps), nearest first; past it a cached light
  shades with its cached faces and a live one unshadowed.
- **Filtering** (`localShadow`): the point moved along its normal by a texel at its distance, then
  M6.6's penumbra from the light's size with fewer taps: a blocker search of 8 gathers over the widest
  penumbra an occluder within 4 m can cast (the occluders' distances from the light averaged as
  distances), then 12 comparison taps over the penumbra, from 1 texel up to the search's radius and
  the guard band; the search is skipped where the widest penumbra is under two texels. The taps follow
  the receiver's plane in the face as the sun's do (`receiverSlope`), on Vogel discs
  (`kShadowDisc8`, `kShadowDisc12`).
- **Quality** (`lights::Quality`, `BF2_REND_VK_LIGHTS=low|medium|high|ultra` until M6.12): low lists
  no light (the baked light everywhere, no effect lights); medium 64² faces, effect lights to 100 m, a
  2048² atlas (16 MB, 784 slots), 8 live faces, 12 first draws a frame; high 128² faces, 200 m,
  4096 × 2048 (32 MB, 392 slots), 24 live, 24 first draws (the default); ultra 128² faces, the camera's
  range, 4096² (64 MB), 48 live, 36 first draws. Muzzle flashes take the quality's face size too (the
  64² the decision allows is not used: one face size per atlas).
- **The retail side** (`retail::lightsUpdate`, from the world half after the scene walk): every
  point and spot light the light manager owns (`getLightsByMask(0, 0)`), dynamic ones only while
  enabled (the placed lamps are registered disabled and kept, as `updateXpLight` keeps them). Range:
  the outer attenuation, times `dynamicLightRangeScale` for all but the lamps (`xpLightFillRecord`).
  Intensity: retail lights with `colour (1 - d² / range²)` per unit of the sun's colour (RaShaderBM's
  point light), so the intensity is `colour * retailLux * 0.75 / 0.8789 * (range / 2)²`, which gives
  the same illuminance at half the range. Kind: a lamp is a template with `castsStaticShadow` (the
  content marks every light dynamic); a muzzle flash an `em_muzz` template (live shadow, 3 cm source,
  10 cm ahead of the muzzle along its z axis, its carriers left out, the viewer's own when a carrier
  draws in the overlay); a burning wreck `em_dstate` (cached, 1 m source); an explosion any other
  `exp` template (cached, a fifth of its range, 0.3 to 3 m); the rest (backblast, missile ignition)
  live with a 20 cm source. Spots take their cone angles as full angles in degrees. The per-object
  light gathers of the static, bundled and skinned meshes are no longer logged as skips.
- **Checks.** `BF2_REND_VK_LIGHTS_DEBUG=atlas` draws the cached atlas (the live one in its lower
  right corner) as an inset at the lower left; `=cells` tints every surface by its cell's light count
  (grey none, blue through green to red at 16). `BF2_REND_VK_LIGHTS_SHADOWS=off` lights unshadowed,
  `BF2_REND_VK_LIGHTS_GAIN=<k>` multiplies every intensity, `BF2_REND_VK_LIGHTS_DUMP=1` logs the
  submitted lights every 300 frames. The calibration is measured on the GPU (`lights::measure`,
  `locallightcheck.slang`): the adapter measures the first lamp, muzzle flash and explosion it sees at
  half their range and logs `lights: measured ...` beside retail's value. `tools/rendvk/lights.txt`
  (Dalian Plant's lamps, the fade distance, the own flash, a grenade), `lights-debug.txt` (the same
  with both debug views), `lights-cleansweep.txt` (Clean Sweep's bases) and `lights-lamps.txt` (two
  lamp views alone). A timing run gives the cost: the passes `cull local views`, `light faces`,
  `light live faces`, `light measure`, the counts `lights listed`, `lights shadowed`, `lights first
  draws`, `lights live faces`, `lights movers`, `lights cached`.

### Fog and the draw range

Since M6.8 (`Fog/Fog.{h,cpp}`, `Fog/Blocks.h`, `Shaders/fog.slang`; the retail side
`Adapter/Fog.cpp`; M6 decision 4) every forward surface, the water and the sky take an exponential
height fog, and the view ends on the range's sphere in full fog.

- **The model.** An extinction at a reference height that falls by e every 1 / falloff metres above
  it, starting at a distance from the viewer; the optical depth along the ray is integrated in
  closed form. The fog's light is its colour plus a lobe of the sun's colour towards the sun
  (`pow(cos, sharpness)`, its peak a share of the colour's luminance). Colours are in the
  environment's units, so the sky draws them as they are and the lit surfaces multiply them by the
  environment's intensity and the exposure. The frame constants carry one `FogFrame`; `air()`
  applies it to the premultiplied colour (colour times the transmittance plus the fog's light times
  what is left and alpha, so blended and additive draws take it alike), `airWater()` dims the water's
  own light and adds the fog's where the water covers what is behind it (what is seen through the
  water was fogged when it was drawn). The overlay's frame shares the scene's fog; the depth views'
  and the bakes' frames have none.
- **The range's end.** The transmittance is eased to 0 from 85 % of the range to the range
  (`fog::kWindowStart`), so every view ends in full fog colour whatever the fog's density at the
  viewer's height. The world half keeps the range at retail's far plane (the level's view distance)
  and moves the projection's far plane to twice it (`scene::withFarPlane`), so its flat cut never
  falls inside the range: the GPU scene's culling, the ground and the water all end on the sphere.
  `scene::viewPlanes` gives a perspective view whose range ends before its far plane a far plane at
  the range along its axis (which never cuts inside the sphere), so the ground, the scatter, the
  particles and the decals leave out what lies only beyond it. The far plane the engine reads is
  unchanged.
- **The sky** takes the fog in a band above the horizon: full fog colour at and below the horizon,
  easing to the sky's own colour over about 10 degrees of elevation (`fog::kHorizonBand`), so the
  range's end meets it without a line and the clouds above stay as retail draws them (owner decision,
  M6.8: the height fog over the range, as first settled, washed Dalian Plant's clouds out to about 20
  degrees, its 300 m scale height being large next to the 610 m range). The dome's record carries its
  dome-to-world matrix for the direction and the fog block; under water the dome is the water's fog
  colour as before. The environment's capture takes the same band, and captures again when the fog's
  colour changes.
- **The retail layer** reads the fog retail would draw this frame: the `FogRange` coefficients and
  `FogColor` that `postProductionUpdateFog` writes, already blended to the water fog over the first
  10 m below the surface. The depths where retail's `calcFog` has taken 50 % and 90 % (by bisection,
  in view depth) become the extinction and the start distance (`fog::fitDepths`): exact where the
  start falls after the viewer, the 90 % depth alone otherwise. The reference height is the median
  height of the finest heightfield region; above water the scale height is 300 m (decided, M6.8),
  under water there is no falloff. The colour goes from the content's gamma space to linear; the
  sun's lobe peaks at 0.35 of the colour's luminance, sharpness 8. Each new fit is logged (`fog:
  retail start ...`) with retail's numbers, the native fog's and its transmittance at retail's depths
  and at the range, measured on the CPU (`fog::transmittance`, the shader's integral). The fit
  ignores what retail's wall shape does short of the 50 % depth: Dalian Plant's fog starts at 439 m,
  where retail's has already taken a tenth at 300 m.
- **Switches.** `BF2_REND_VK_FOG=off` removes the fog and the window; `BF2_REND_VK_FOG_HEIGHT=<m>`
  sets the scale height (0: no falloff), `BF2_REND_VK_FOG_SUN=<k>` the sun's lobe.
  `tools/rendvk/fog.txt` holds Dalian Plant's views from the ground, the sea, a hilltop, the air and
  up into the horizon; `fog-level.txt` logs any level's fit (`--map`) and captures its spawn view.

### Glare sprites

Since M6.9 (`Glare/Glare.{h,cpp}`, `Glare/Blocks.h`, `Shaders/glarevis.slang`, `glare.slang`; the
retail side `Adapter/Flare.cpp`, `Sky/SkyDomeFlareDraw.inc` and the bundled glows in
`Import/BundledMesh.cpp` and `Mesh/BundledMeshScene.cpp`; M6 decision 7) the sun flare and the
light glows are glare sprites: textured squares facing the camera, added over the scene.

- **A sprite** is a world point, or a direction at infinity, with a texture (read through its sRGB
  view, alpha unused), a half side (metres, or the tangent of half its angle), a test radius in the
  same units, a luminance per unit of the texture (cd/m2), an optional fade by its angle from the
  view's axis (`saturate((cos + offset) * scale)`), a time constant, and optionally an owner instance
  of the GPU scene, without which it does not draw (alive, shown, world layer;
  `gpuscene::shown`). The CPU hands over changes only: the records live in a buffer of 1,024 slots,
  uploaded when they change, with the frame's list of drawn slots; texture descriptors are resolved
  again each frame, so a texture made again or given its image is followed.
- **Visibility** (`glare::update`, run by `scene::begin` before the scene pass): one workgroup per
  listed sprite, 32 samples on a disc of the test radius facing the camera (a Vogel spiral),
  projected with the last frame's camera onto the last frame's depth (`scene::previousDepth`, so a
  frame late, which the smoothing hides). A world point's disc lies at its centre pulled one radius
  towards the camera, so its lamp's housing does not hide it, and a sample sees it where the surface
  there (its distance along the view from the depth and the projection's terms) lies beyond; a sprite
  at infinity is seen where nothing was drawn (the sky). Unlike retail's ray against the collision
  meshes, the depth hides a glow behind any drawn wall: Dalian Plant's rooms' ceiling lights no longer
  shine through their buildings. Samples off the view
  or behind the camera are left out; none left is 0. The persistent visibility moves towards the
  share with `1 - exp(-dt / t)` (0.1 s), from 0 for a new sprite. No readback, no query.
- **The draw** (`glare::draw`, from the world half after the blended draws, in retail's additive
  queue's place): one instanced draw of six vertices per sprite, additive, both faces, no depth
  test, the mask written as an additive particle writes it. The vertex stage scales the luminance by
  the visibility and the angle fade and drops a sprite past the view's range; the fragment stage
  applies the pre-exposure and the air (`air()`, additive with alpha 0) at the sprite's centre, or
  for one at infinity the sky's horizon band (`fogSkyTransmittance`).
- **The flare** (retail layer): the Vulkan `SkyDome::drawFlare` keeps the D3D9 body's decisions in
  pass 1 and hands the flare over (`retail::flareSet`): the configured `Skydome.flareDirection`
  negated when its components sum to 0.01 or more, else the sky light's, scaled by the dome scale
  times -0.001 (so every vanilla level's flare lies towards its sun, above the horizon: Dalian Plant's
  configured direction sums to -0.91 and the sky light's is taken); the angle the flare template's
  half side spans at that distance; the flare texture; the environment's intensity as the luminance,
  the sky's units (retail adds the texture to the display's values, which clips the sky near the sun
  to white; added in linear light it tints the sky until the tonemap and exposure are tuned, M6.10);
  retail's angle fade (cos - 0.9, times 10: full at the view's centre, gone 26
  degrees off it). Under water it is hidden, and in any frame pass 1 does not run
  (`retail::flareFrame`). Retail's `flareFadeAdd` and `flareFadeMul`, which act on the occlusion
  query's ratio, are logged and left out when the console changes them.
- **The glows** (retail layer): each bundled template's lod-0 `alpha_one` parts become glows at
  import (the box of the vertices their indices reach; a square not centred on part 0's origin or not
  flat is logged and drawn about its centre). The bundled hand-over gives each glow of the mesh's
  geom a sprite owned by its instance, at the square's centre placed by part 0's matrix, half its
  larger side, a test radius of a twentieth of that (0.1 m for `glow3`, about a light fixture; a
  larger disc, pulled further towards the camera, carried a ceiling light's test through its thin
  wall and the light leaked), its material's
  colour map, and `retailLux / pi` per unit, as bright as an unlit additive particle. Retail's ray to
  the camera and its fade are replaced by the visibility.
- `tools/rendvk/flare.txt` holds Dalian Plant's sun in the open and off the view's axis, behind
  three buildings, and two buildings' ceiling-light glows hidden by their walls from in front and
  from behind.

### Post-production and the tonemap

Since M6.10 (`Post/Post.{h,cpp}`, `Shaders/post.slang`; the retail side
`Adapter/PostProduction.{h,cpp}` and `RendDX9/PostProductionFrameWorkShared.inc`; M6 decision 8)
the picture after the scene is the post module's: the bloom, two screen effects, the tonemap with
its look, and the exposure's console row.

- **Order** (`scene::end`): the temporal resolve (when on), then the bloom chain on the resolved
  light, then one tonemap pass that mixes the bloom in, applies the concussion and the look and
  encodes sRGB, into SMAA's or the sharpening's input or the swapchain; then SMAA and the
  sharpening; last the camera feed. With the feed on, what would have gone into the swapchain goes
  into a target of its format (`post::output`, `aa::FrameInputs::output`) and the feed writes the
  swapchain; off, it costs nothing. The 2D halves draw over the result.
- **The bloom**: six levels from half the scene's size down (rgba16f), each from the one above by a
  13-tap filter (Jimenez 2014; the first weights its groups against their brightness so a lone bright
  pixel does not flicker), then added back up with a 3x3 tent and additive blending. The top level
  holds all six summed; their mean is lerped into the light at the bloom share (`renderer.bloom`,
  `BF2_REND_VK_BLOOM`), so light is spread, never added.
- **The concussion** (by a strength from 0 to 1): the chain's second level (every level below it,
  summed) mixed in, a quarter at the centre rising to all of it in the corners; a second copy of the
  scene drifting by up to 1.2 % of the height, at 30 %; 60 % of the colour drained; the edges
  darkened by up to 55 %. All from the current frame: the temporal history stays the scene's.
- **The tonemap**: AgX (the polynomial fit), with a look applied in its curve space as Blender's
  looks are: `(x * slope + offset) ^ power`, then the saturation about the luminance
  (`renderer.look "slope,offset,power,saturation"`, `BF2_REND_VK_LOOK`). The exposure stays manual:
  `renderer.ev100` (or `BF2_REND_VK_EV100`), read at the next frame.
- **The settled values** (M6.10, tuned on Dalian Plant, FuShe Pass, Strike at Karkand and Dragon
  Valley for a good look on all four, not for retail's): EV100 14.5, a bloom share of 0.04, and the
  look slope 1, offset 0, power 1.1, saturation 1.15. One exposure serves every level: the levels'
  own suns keep their differences (Dalian Plant's overcast stays darker than Dragon Valley's sun).
- **The camera feed** (strength, tint, noise, bands, roll, tear, floor), on the tonemapped picture:
  monochrome with the shadows lifted a little, the tint, grain made in the shader each frame in
  cells of the line height (two pixels at 1080p), dropout lines, scanlines, a narrow band rolling
  down the screen in which groups of three lines tear sideways, a slight barrel that keeps the
  corners, and a vignette.
- **The retail layer**: the Vulkan build compiles `Adapter/PostProduction.cpp` in place of
  `RendDX9/PostProductionFrameWork.cpp`. Both include `PostProductionFrameWorkShared.inc`: the owner,
  its three tables, the tinnitus listener, the mode selector and presets, the fog record, the console
  accessors (moved unchanged; the D3D9 unit's object has the same functions at the same sizes). The
  Vulkan unit makes the owner without the effect and the helper textures. Each frame, under retail's
  condition for its composite, the world half calls `retail::postProductionFrame` before the scene
  ends: the TV (owner byte +0x27) becomes the feed (the TV colour as the tint, twice the interference
  as the noise, seven times the distortion frequency as the bands, the roll as their speed, the
  scale as the tear, the ambient as the floor); a started tinnitus becomes the concussion, smoothed
  over the record's attack, hold and release in seconds, counted on in retail's frame count so a
  re-arm (a new explosion) restarts the attack from the current level, and ended as retail's draw
  ended it (state 2). The expansion's night-vision gradient, flashbang, gas mask and distortion, the
  noise-texture overlay and the glow pass are logged once and not drawn.
- `tools/rendvk/postfx.txt` drives both on Dalian Plant: the feed through the console's TV switch
  (`renderer.tvColor 1/1/1`, as the TV preset sets it; without it the tint is black), and the
  concussion through the first explosion anywhere (`vars.set sound-tinnitus-range 1000`, then back to
  retail's 0.6).

### Code-made textures

Since M6.16 every texture of the Vulkan build is a `gfx::Texture` (decision 11); since M6.18 there
is no D3D9 texture at all, and a lock of a texture without an image of its own stops
(`textureWithoutImage`).

- `TextureManager::create2DOrVolumeTexture` and `createCubeTexture` (the Vulkan bodies in
  `Texture/TextureManagerCreate.inc`) give the `EngineTexture` a zeroed image of its own
  (`texture::makeImage`): a GPU texture for the default and managed pools, a CPU image for the
  system-memory pool. They keep the D3D9 bodies' choices (the device-reset arm's description, the
  manager's pool, the caller's description written into the wrapper); a render-target or
  depth-stencil texture is logged once and refused, since nothing in the Vulkan build draws into a
  retail target. Locks read a GPU level back (as for file loads) or point into the CPU image.
- `UpdateSurface` from a system-memory texture into a GPU one is `texture::copyRegion`: the rectangle
  of the CPU image is uploaded into the GPU texture with `Device::uploadRegion`. The name tags (the
  blank row, the rank icons: `ntUpdateSurface`) and the font's glyphs (`FontPorted::drawToTexture`,
  through `glyphCopyBegin`, `glyphCopy` and `glyphCopyEnd`, whose D3D9 versions in
  `GeomMisc/FontSystem/FontGlyphCopy.inc` are the shipped statements) copy this way. Uploads land
  before the frame's commands, so a texture drawn and changed in one frame shows the change in both
  draws; the name tags change their texture before they draw.
- Swiff's images (`Swiff/SwiffRenderTextures.inc`, in place of `Geom/SwiffRenderTextures.inc`):
  a registry record keeps a `SwiffImageObject`, a reference-counted holder of a `gfx::Texture`, as
  its IUnknown, so the records' counting is unchanged. Files are decoded by `texture::decodeImage`
  (`Texture/ImageFile.{h,cpp}`: PNG through libpng and JPEG through libjpeg without gamma or colour
  conversion, TGA and BMP read there, DDS through the texture module's reader), where D3DX decoded
  them; the upload slots' A8 and A8R8G8B8 images are uploaded as given. One level each: D3DX built a
  full chain, but every Swiff draw samples the first level.
- The movies' frames (`Movie/VideoTarget.inc`, in place of `GeomMisc/MenuRend/VideoTarget.inc`): a
  one-level X8R8G8B8 GPU texture; Bink copies each frame into CPU memory, which is uploaded. The
  texture survives a device reset, so the device-loss listener has nothing to do.
- The high-DPI font atlases (`hidpiCreateTexture`) are `texture::createFilled` textures.
- The light manager makes none of its start-up textures (the specular LUTs, the white, black and
  framed textures, the black cube, the normal cube, the shadow targets; `Geom/XpLightManager.cpp`,
  four hooks): nothing native reads them, and its shadow pass is not drawn. Its shadow-resource
  creation succeeds with no resources, so dynamic shadows stay on for the menu's setting.

`Draw2D::Draw` names its textures as `gfx::Texture`s only.

### Where the code lives

- `Code/RendVk/` holds all new renderer code. It sits outside `Code/BF2/` on purpose: every
  `.cpp` under `Code/BF2/` is picked up by the engine's recursive source glob and the MSVC
  all-TU build.
- `Code/RendVk/RendVk.cmake` is the flavour's manifest. Its `BF2_REND_VK_REPLACED` list names
  the `Code/BF2/` files of the D3D9 renderer that the flavour leaves out, and
  `BF2_REND_VK_SOURCES` lists what it adds. The rest of the renderer image is built as usual.
- Porting a geometry renderer: first move its draw functions out of the shared file into their
  own file under `Code/BF2/` (a pure move, same behaviour, D3D9 build unchanged). Then write the
  new draw half under `Code/RendVk/`, add the moved file to `BF2_REND_VK_REPLACED` and the new
  one to `BF2_REND_VK_SOURCES`. Where the draw functions use types private to their translation
  unit, they move into an `.inc` file that the unit includes in place, and the Vulkan build
  includes its own `.inc` from `Code/RendVk/` instead (an `#if defined(BF2_REND_VK)` hook); the
  first was `Geom/SwiffRenderDraw.inc` (M1.5), then `GeomMisc/FontSystem/FontRendererDraw.inc`
  (M1.6) and `GeomMisc/MenuRend/FSMoviePlayerDraw.inc` (M1.8). The world half of
  `Renderer::renderFrame` moved the same way, into `RendDX9/BF2RenderWorld.inc`, included inside
  the function's body (M2.3). Load halves move the same way: `RendDX9/TextureManagerLoad.inc`
  (M2.5), `Geom/StaticMeshBuffers.inc` (M2.6), and so do the queued draw halves:
  `Geom/StaticMeshDraw.inc` (M2.7). The terrain's (M2.9) went with the retail terrain in M4.6,
  when the flavour replaced its whole units; what other code shares of them moved the same way
  into `Geom/TerrainShared.inc`, `TerrainDrawShared.inc` and `TerrainAabb.inc`, which the retail
  units and the adapter both include. The sky's (M2.10): `Geom/SkyDomeDraw.inc`. Check the move by compiling
  the unit before and after and comparing the objects (when functions change order, their
  instructions, symbols and `.rodata`).
- A 2D draw half (since M6.15) keeps the shipped body's logic but none of its D3D9 side: no state
  manager, no effect `Begin` or parameters, no buffer-manager buffer. Where the shipped body sets
  state or parameters, the shared unit calls a seam (`displayStates`, `ntSetValue`,
  `uploadStateParams`, ...) whose D3D9 version, in the unit's own `.inc`, is the shipped statements
  unchanged, and whose Vulkan version records the values in the half's own state; parameters an
  effect keeps between draws stay kept the same way. The half then records its draw through
  `Code/RendVk/Draw2D/` with that state given explicitly: blend, cull, alpha test and depth per draw,
  and a current clip (viewport, scissor, Swiff's stencil masks, the colour writes) that the retail
  layer sets where retail set that state. Its vertex and index buffers are CPU memory
  (`draw2d::CpuBuffer`), locked as before and copied into the frame's memory at the draw. A queued
  draw half (M2.7) keeps its walk's CPU work and adds draws to our queue instead of render queue
  entries; no effect, state manager or D3D9 resource takes part.
- `Code/RendVk/Scene/` is the 3D scene's frame (M2.3). `Scene.h` owns the scene targets (linear
  RGBA16F colour, D32F reverse-Z depth: cleared to 0, tested with `greaterEqual`; since M6.4 the
  motion and the mask, and `AntiAliasing.{h,cpp}` the temporal history and SMAA's targets), builds the
  frame's camera from `IRenderView` (`makeView`: its world-to-view matrix, and its projection
  rebuilt as reverse-Z from the near and far distances), writes the frame constants
  (`Shaders/frame.slang`, read through the bindless table) and tonemaps the scene into the
  swapchain (through `Post/`, M6.10: the bloom, the concussion, AgX with its look and sRGB encoding;
  `Shaders/scene.slang` until then); `scene::CpuTimer` adds its
  scope's time to a `cpu:` item of the timing file. `DepthViews.{h,cpp}` are the depth views
  (M6.5, Depth views above). `Spheres.{h,cpp}` are the
  material spheres (`BF2_REND_VK_SPHERES`, Lighting above). `Scene/BF2RenderWorld.inc` is the
  world half of `renderFrame` in the Vulkan build: it keeps the D3D9 half's order and CPU work
  (light frame, the `ObjectDrawer`'s queue fill, the fog update the nametags read; retail's particle
  frame left with its renderers in M5.13),
  opens the scene with the camera and the light manager's light (`SceneLight.cpp`, M2.8), draws the
  GPU scene's buckets (M3.6), calls the ported passes in their places and logs each unported one once
  (`scene::skip`, naming the task that ports it); the Ra queues the frame filled are emptied
  without drawing (`renderQueuesDiscard`, `RenderQueues.cpp`), and so is the compiled-road queue
  (`roadCompiledRendererDiscard`, M2.11; since M5.13 in `Adapter/RoadRenderers.cpp`): a skipped pass whose renderer
  is filled during the frame must still empty it, or it grows every frame and keeps the level's
  pointers past an unload. After the tonemap it clears the
  back buffer's depth and stencil, and everything drawn after the world half (nametags, HUD,
  console, menus) draws over the scene through the 2D helper (`Draw2D/`). The first frame logs
  whether the reverse-Z projection matches the render view's own. The targets are destroyed when
  the screen closes (`scene::release`, through `rendvk_release_device_objects`).
  `BF2_REND_VK_SCENE_GRID=<y>` draws a debug grid on the plane at height y (metres), to check the
  camera and depth without any ported geometry.
- `Code/RendVk/Texture/` is the renderer's own texture loading (M2.5, Textures above):
  `TextureManagerLoad.inc` (the Vulkan file load, included by `RendDX9/TextureManager.cpp`),
  `Texture.{h,cpp}` (the DDS reader, `texture::of`, the GPU and CPU arms of `textureLock`,
  `EngineTexture`'s GPU texture or CPU image, since M6.16 the code-made textures' helpers),
  `TextureManagerCreate.inc` (M6.16, the Vulkan `create2DOrVolumeTexture` and `createCubeTexture`),
  `ImageFile.{h,cpp}` (M6.16, Swiff's image files decoded), `Formats.h`, the D3D9-to-GPU format table, since M4.3
  texture composition (`Compose.{h,cpp}`, `Shaders/compose.slang`) and since M5.4
  coverage-preserving mips (`Coverage.{h,cpp}`, `Shaders/coverage.slang`).
- `Code/RendVk/Mesh/` is mesh geometry in the pool (M2.6, Mesh geometry above):
  `StaticMeshBuffers.inc` (the Vulkan `StaticMeshTemplate::buildVertexBuffers` and
  `buildIndexBuffer`, included by `Geom/StaticMeshMaterial.cpp`) and `Mesh.{h,cpp}` (the template's
  `Geometry`, uploading into and releasing from the pool, the load totals); the static meshes'
  touch (M3.6): `StaticMeshDraw.inc` (the Vulkan `StaticMesh::draw`, included by
  `Geom/StaticMesh.cpp`) and `StaticMeshScene.cpp` (the instance's state in the scene's terms);
  the bundled meshes' (M3.11): `BundledMeshBuffers.inc` (the Vulkan `buildVertexBuffers`,
  `buildIndexBuffer` and `finalizeMaterials`, included by `Geom/BundledMeshTemplate.cpp`),
  `BundledMeshDraw.inc` (the Vulkan `BundledMesh::draw`, included by `Geom/BundledMeshDraw.cpp`)
  and `BundledMeshScene.cpp`; the skinned meshes' (M3.12): `SkinnedMeshBuffers.inc` (the Vulkan
  `buildVertexBuffers`, `buildIndexBuffer` and `finalizeMaterials`, included by
  `Geom/SkinnedMeshTemplate.cpp`), `SkinnedMeshDraw.inc` (the Vulkan `SkinnedMesh::draw`, included
  by `Geom/SkinnedMesh.cpp`) and `SkinnedMeshScene.cpp`.
- `Code/RendVk/Adapter/` is the engine adapter (M3.7, Engine adapter above): `Drawer.cpp` (the
  `ObjectDrawer`'s replacement and its factory), `DrawerConsole.inc` (its console rows, included by
  `Geom/ObjectGeometryConsole.cpp`), `Census.{h,cpp}` (the counts of its walk, moved from
  `Mesh/ObjectCensus` in M3.7), since M4.6 `Terrain.cpp` (the terrain object, Terrain above) and
  since M5.5 `Overgrowth.cpp` (the overgrowth object, Trees above) and since M5.6 `Undergrowth.cpp`
  (the undergrowth object, Scatter above).
- `Code/RendVk/Import/` is the retail import layer (M3.5, Retail import above): `StaticMesh.{h,cpp}`
  (parts, material translation, the surface-class table, refresh) and the retail static layers'
  block (`StaticLayersBlock.h`, shared with Slang); its shaders are `Shaders/staticlayers.slang`
  and `staticlayersscene.slang`. Since M3.10 also `Terrain.{h,cpp}`, the terrain surface's import,
  since M3.11 `BundledMesh.{h,cpp}`, since M3.12 `SkinnedMesh.{h,cpp}` and
  `ObjectNormals.{h,cpp}` (the object-space normal maps' conversion), since M4.2
  `TerrainHeights.{h,cpp}` (the heightmap cluster into the heightfield) and since M4.3
  `TerrainMaps.{h,cpp}` (the patches' and the ring's maps stitched into world-space textures) and
  since M4.6 `TerrainFile.{h,cpp}` (what the terrain needs of `terraindata.raw`).
- `Code/RendVk/Heightfield/` is the heightfield (M4.2, Heightfield above): the regions, their
  textures and table, the normals pass, the query and the debug view (`Heightfield.{h,cpp}`) and the
  table shared with Slang (`Blocks.h`); its shaders are `Shaders/heightfield.slang` (no entry points)
  and `heightfieldpasses.slang`. The cluster's import is `Import/TerrainHeights.{h,cpp}`.
- `Code/RendVk/Ground/` is the ground's quadtree, selection and draw (M4.4, M4.5, Ground above):
  `Ground.{h,cpp}` and the records shared with Slang (`Blocks.h`); its shaders are
  `Shaders/ground.slang` (no entry points; the vertex placement), `groundpasses.slang` (the selection
  and the debug view) and `grounddraw.slang` (the draw and its check).
- `Code/RendVk/Sky/` is the sky dome (M2.10, Sky above): the Vulkan
  `SkyDome::onRenderPathNotification` (`SkyDomeDraw.inc`, included by `Geom/SkyDome.cpp`) and the
  record, pipelines and draw (`Sky.{h,cpp}`), drawn with `Shaders/sky.slang`; since M6.9 the Vulkan
  `SkyDome::drawFlare` (`SkyDomeFlareDraw.inc`), which hands the flare to `Adapter/Flare.{h,cpp}`.
- `Code/RendVk/Glare/` is the glare sprites (M6.9, Glare sprites above): `Glare.{h,cpp}` and the
  record shared with Slang (`Blocks.h`); its shaders are `Shaders/glarevis.slang` (the visibility)
  and `glare.slang` (the draw).
- `Code/RendVk/Post/` is the picture after the scene (M6.10, Post-production and the tonemap above):
  the bloom, the concussion, the tonemap and the camera feed (`Post.{h,cpp}`, `Shaders/post.slang`);
  `Adapter/PostProduction.{h,cpp}` is retail post-production's Vulkan unit.
- `Code/RendVk/Material/` is the native material system (M3.3, Material system above): the
  registry, instances, material buffer and pipelines (`Material.{h,cpp}`), the parameter blocks
  shared with Slang (`Blocks.h`), the standard surface (`Standard.{h,cpp}`), the terrain surface
  (`TerrainSurface.{h,cpp}`, M3.10), the foliage surface (`Foliage.{h,cpp}`, M5.4) and the start-up
  checks (`Check.{h,cpp}`, `TerrainCheck.cpp`); its shaders are `Shaders/material.slang`,
  `standard.slang`, `terrainsurface.slang`, `foliage.slang`, `foliagescene.slang`,
  `foliageblended.slang`, `materialcheck.slang` and `terrainsurfacecheck.slang`.
- `Code/RendVk/Overlay/` is the ground overlay (M5.7, Ground overlay above): levels, meshes,
  writers and the view's block (`Overlay.{h,cpp}`, `Blocks.h`); its shaders are
  `Shaders/overlay.slang` (the ground's sampling) and `overlaywrite.slang` (the writers). The roads'
  adapter is `Adapter/Roads.{h,cpp}`.
- `Code/RendVk/Froxel/` is the froxel grid (M5.8, Froxel grid above): the grid, lists and their
  binning (`Froxel.{h,cpp}`) and the blocks shared with Slang (`Blocks.h`); its shaders are
  `Shaders/froxel.slang` (the lookup) and `froxelbin.slang` (the binning).
- `Code/RendVk/Decal/` is the decals (M5.8, Decals above): `Decal.{h,cpp}` and `Blocks.h`; its
  shaders are `Shaders/decal.slang` (applied by the surfaces) and `decalcull.slang` (the frame's
  pass). The adapter is `Adapter/Decals.{h,cpp}`, with its hooks in `Geom/DecalSystem/DecalObject.cpp`
  (add) and `DecalManager.{h,cpp}` (freeRecord, resetPool).
- `Code/RendVk/Particle/` is the particles (M5.9, Particles above): emitters, instances, rings and
  the frame's passes (`Particle.{h,cpp}`) and the blocks shared with Slang (`Blocks.h`); its shaders
  are `Shaders/particle.slang` (shared), `particlesim.slang` (the simulation, keys and mesh rows) and
  `particledraw.slang` (the blended pipeline's particle path). The test scene is
  `Scene/ParticleTest.{h,cpp}`; the retail effects' adapter is `Adapter/Particles.{h,cpp}`.
- `Code/RendVk/Water/` is the water (M5.11, Water above): the waves' simulation, the surface model,
  the sea, the bodies and the pass (`Water.{h,cpp}`) and the blocks shared with Slang (`Blocks.h`); its
  shaders are `Shaders/water.slang` (the surface), `waterscene.slang` (the water pass's entries for the
  GPU scene's water bins and the sea) and `watersim.slang` (the simulation). The retail import is
  `Import/Water.{h,cpp}`, with the water templates' surfaces in `Import/StaticMesh.cpp`.
- `Code/RendVk/Scatter/` is the scatter (M5.6, Scatter above): layers, types, the ground's inputs,
  the stream and its writer (`Scatter.{h,cpp}`); its shader is `Shaders/scatter.slang`.
- `Code/RendVk/Wind/` is the wind (M5.4, Lighting's Wind above): the settings and the frame's state
  (`Wind.{h,cpp}`) and the block shared with Slang (`Blocks.h`); its shader module is
  `Shaders/wind.slang`.
- `Code/RendVk/Light/` is the native lighting's CPU side (M3.4, Lighting above): the light block
  shared with Slang (`Blocks.h`), exposure and the environment's capture and filtering
  (`Light.h`, `Environment.cpp`) and the start-up check (`Check.{h,cpp}`); its shaders are
  `Shaders/lighting.slang`, `environment.slang` and `lightcheck.slang`. `Gfx/ShaderShared.h` holds
  the row types that `Light/Blocks.h` and `Material/Blocks.h` are written in.
- `Code/RendVk/GpuScene/` is the GPU scene (M3.6, GPU scene above), which replaced M2.7's queue
  (`Code/RendVk/Queue/`); its records are read by `Shaders/meshscene.slang`, and the standard
  surface's scene entry is `Shaders/standardscene.slang`.
- `Code/RendVk/Lod/` generates levels of detail (M3.8, GPU scene above) with meshoptimizer, and thins leaf cards (M5.12).
- `Code/RendVk/Impostor/` bakes and draws impostors (M5.12, Impostors above): `Impostor.{h,cpp}`, the
  block shared with Slang (`Blocks.h`), `Shaders/impostorscene.slang` and `impostormip.slang`; the
  models' bake entries are their scene shaders' `psBake`.
- `Code/RendVk/Draw2D/` is the 2D draw helper (menu, HUD, fonts): one vertex format, one shader
  (`Shaders/ui.slang`), D3D9 clip space and pixel centres, the D3D9 blend, stencil, cull and
  alpha-test states. Its pipelines for the menu are made when the device is created. Since M6.3 a
  draw can take the vertices' z through its transform (`kDepth`) and sample a second texture at a
  second pair of coordinates (`LayeredVertex`), which masks the first's alpha, is mixed into it or
  replaces it past a threshold of u (`Layer2`); the second layer shares `texGenT`'s place in the push
  constants, so a draw has one or the other.
- `Code/RendVk/Hud/` is the in-game HUD's draw halves (M6.3): `QuadDrawerDraw.inc` (included by
  `GeomMisc/MenuRend/QuadDrawer.cpp`; `flush` records its batch through `Draw2D` with the pass,
  textures and matrices of the drawer's own state) and `NameTagDraw.inc` (included by
  `Geom/NameTagRendererDraw.inl`; each name-tag draw runs its `Nametag.fx` technique's vertex shader
  on the CPU from the parameters read back from the effect and the vertices read back from its
  buffers, and records the pixel shader as a `Draw2D` texture mode). An effect's texture parameter
  cannot hand back a file-loaded texture, which has no D3D9 texture, so the renderer remembers the
  texture each texture parameter was last given (`texture::effectTexture`, filled by
  `FXParameterImpl::setValue` and forgotten when the texture is destroyed).
- `Code/RendVk/Gfx/` is the graphics layer, built as `bf2_rendvk_gfx`. It includes Vulkan,
  SDL and VMA headers only, never D3D or engine headers, and its public headers expose none of
  their types. Its resource types (handles, formats, usages) are in `Gfx/Resources.h`, pass and
  pipeline descriptions in `Gfx/Commands.h`, the device, frame and command list in
  `Gfx/Device.h`; `Gfx/DeviceImpl.h` is the Vulkan state shared by the layer's own files only.
  A frame is recorded from `Device::beginFrame` to `Device::present`; passes, layouts and their
  barriers are the layer's business. Loaded geometry goes into the device's geometry pool (M2.4,
  `Gfx/Pool.cpp`): `Device::allocate` cuts a range from a few 64 MB gpu buffers, `upload` fills it
  through staging, and `free` gives it back once the GPU is done with it; shaders read the
  vertices through the bindless table with the vertex-pulling helpers in `bindless.slang`
  (`loadElement` decodes the element types mesh files store), and index data is bound from the
  same buffers. When the device is created it checks uploads and passes by
  reading results back (`Gfx/Check.cpp`, `Shaders/check.slang`), likewise the geometry pool and
  vertex pulling, and refuses to start if any is wrong.
- `Code/RendVk/External/` holds vendored third-party code: VMA (`External/vma/README.md` names
  the release and checksums) and meshoptimizer's simplifier (`External/meshoptimizer/README.md`),
  built as `bf2_rendvk_meshopt` and prelinked into the renderer image with it.
- `Code/RendVk/Shaders/` holds the Slang sources. `bindless.slang` declares the bindless table
  and must match `Gfx/Bindless.cpp`. The pack format is described in
  `Gfx/ShaderPack.h`, which reads it; `tools/rendvk/pack_shaders.py` writes it.
- No D3D9 device (M6.18, decision of 2026-12-03, The link): `Platform/Gfx/D3D9Subset.h` names
  `IDirect3D9` and `IDirect3DDevice9` in the Vulkan build but declares none of their methods, and
  `D3DX9Subset.h` declares no D3DX function, so no call to either compiles; without them no other
  D3D9 object can be made (our CPU vertex declaration, `Adapter/Buffers.cpp`, is the only
  implementation of a D3D9 interface). The base's `d3d9` and `device` stay null. The retail layer
  answers what used to reach the device: `Adapter/RendererInit.cpp` keeps the caps record (the
  values the stand-in reported, a Shader Model 3 GPU), the format queries (from `Texture/Formats.h`)
  and the x87 control word Direct3D 9 sets for a device created without `D3DCREATE_FPU_PRESERVE`
  (single precision, which the client's arithmetic depends on, `Platform/X87Compat.h`);
  `Adapter/StateManager.cpp` keeps the push bracket and the device-lost listener, has no state to
  set, and refuses a D3D9 draw or clear once per method; `Adapter/Queries.cpp` keeps the query
  bookkeeping (`RendDX9/QueryManagerShared.inc`) with no query type supported, as retail on hardware
  without queries. The D3DX maths the retail layer still uses (the matrix product, the rotation about
  z, the look-at and orthographic projections, a point set's bounds) are `Adapter/Maths.h`, computed
  as the D3DX implementation the build linked before. Retail paths that render, capture or save
  through D3D9 or D3DX (the top-down and hemi-map captures, environment-map generation, the road
  projection, the mesh optimisers, the movie recording, atlas building, texture saving) log once
  through `d3d9PathRefused` (`Adapter/Renderer.cpp`) and do nothing; the atlas builder
  (`TextureAtlas/TextureAtlasBuilder/`) and the editable Ra stream are not built. The client links no
  D3D9 forwarding layer, D3DX, effect library, vkd3d-shader or MojoShader, and its own hitch trace
  (`Platform/macOS/HitchTrace.cpp`), which came with the effect library before.
- `Code/RendVk/Screen/` is the screen (M6.14): it owns the graphics device (`rendvk::device()`),
  its swapchain, the depth target the 2D halves draw with (the D3D9 automatic depth surface) and
  the display's modes. The retail layer's device side opens, resets and closes it
  (`Adapter/RendererInit.cpp`), begins, clears and presents the frame on it
  (`Adapter/RendererDraw.cpp`), and lists its modes and desktop mode (`Adapter/Renderer.cpp`). The
  Vulkan build has no render-path targets (nothing draws into or samples them), no frame-latency
  queries (the graphics layer's frames in flight bound the latency), no start-up probe and no
  second swap chain; the screenshot (`renderer.dumpScreen`) and the harness capture read the
  swapchain back through the graphics layer.
- The draw layer's entry points (M6.17, decision of 2026-12-03, Load paths) are the retail layer's:
  `Adapter/Effects.cpp` (the shader manager, name-only effects whose parameter handles are retail's
  own on the no-op owner, `ShaderParameterShared.inc`, and whose techniques are records made by
  name; the Ra effect manager; `effectBegin` answers no passes and logs once per effect;
  `effectD3dxHandle` stops), `Adapter/Buffers.cpp` (the buffer manager: CPU vertex and index buffers
  with retail's reference counting, declarations as element lists behind our own
  `IDirect3DVertexDeclaration9`, the resource tracker from `ResourceTrackerShared.inc`) and
  `Adapter/RaShaders.cpp` (the Ra parameter blocks from `Ra/RaParameterBlocksShared.inc`; no Ra
  shader is built, and a shader's queue methods stop). The mesh templates read no `.mfx`: their
  technique masks keep every bit at every quality (`staticMeshBuildTechniqueMasks`). Lightmap
  generation is not built; `Adapter/Lightmaps.cpp` answers the teardown and stops the silhouette
  draw. The debug and editor drawers make no D3DX meshes or lines and log once
  (`debugDrawingRefused`); `RenderView`'s inverse and orthographic matrices are its own.
- Hooks in shared files are `#if defined(BF2_REND_VK)` blocks, kept to a line or two. Since M6.14
  the renderer units `RendDX9Init.cpp`, `RendDX9Draw.cpp` and `BF2Render.cpp` hold only their
  device side; their other bodies, and so the hooks named below in `BF2Render.cpp`, are in the
  matching `*Shared.inc`. The first
  is in `Code/RendDX9Abi/PluginEntry.cpp` (`initDll`); `RendDX9/BF2Render.cpp` (the world half's
  include, `Scene.h`) and `RendDX9/RenderQueues.cpp` (`renderQueuesDiscard`) have them since M2.3;
  `RendDX9/Texture.h` (`gpuTexture`), `Texture.cpp` (release and lock) and `TextureManager.cpp`
  (the load's include, with the D3D9 load kept as `loadTextureFromFileD3D9`) since M2.5. The
  sweep's residency test is `textureResident` (`Texture.h`) in both flavours. Since M2.6:
  `Geom/StaticMeshMaterial.cpp` (the buffers' include), `Geom/StaticMeshTemplate.h`
  (`m_gpuGeometry`), `Geom/StaticMeshTemplate.cpp` (releasing it, and no preload of the D3D9 index
  buffer the template no longer has) and `RendDX9/BF2Render.cpp` (sky pass 2, the sun flare, is
  skipped: its mesh has no D3D9 buffers). Since M2.7: `Geom/StaticMesh.cpp` (the draw half's
  include, `Geom/StaticMeshDraw.inc` moved out of it), `Geom/StaticMeshTemplate.cpp` (no `RaShader`
  for the static-mesh techniques) and `RendDX9/BF2Render.cpp` (`Queue.h`, the GPU scene's header since M3.6). Since M2.9, and
  since M4.6 only: `Geom/Terrain.h` (`m_vkFile`, the file's records; the retail terrain's own units
  have no hooks since they left the flavour). Since M2.10: `Geom/SkyDome.cpp` (the dome draw's
  include and the sky headers). Since M2.11: `Geom/RoadCompiledRenderer.cpp` and
  `RendDX9/BF2Render.cpp` (`roadCompiledRendererDiscard`). Since M3.5: `Geom/StaticMeshTemplate.h`
  (`m_import`), `Geom/StaticMeshTemplate.cpp` (`staticRelease` before the shaders go) and
  `Geom/StaticMeshMaterial.cpp` (`staticMaterials` at the end of `finalizeMaterials`'s first pass).
  Since M3.6: `Geom/StaticMesh.h` (`m_scene`), `Geom/StaticMesh.cpp` (`~StaticMesh` removes the
  scene instance) and `RendDX9/BF2Render.cpp` (the GPU scene and census headers, the counts at the
  level-unload event, and no preload scan). Since M3.7: `Geom/ObjectGeometryConsole.cpp` (the adapter's console
  rows' include) and `RendDX9/BF2Render.cpp` (no culling overlay). The adapter needed two changes in
  both flavours: the drawer's engine-facing half moved into `Geom/ObjectDrawerEngine.{h,cpp}`, and
  `BF2Render.cpp` calls the drawer's slots through its table. Since M3.10: `Geom/Terrain.cpp` (the
  surface's import at the end of `load` and its release at the start of `~Terrain`). Since M3.11:
  `Geom/BundledMeshTemplate.h` (`m_gpuGeometry`, `m_import` and a `buildIndexBuffer` override),
  `Geom/BundledMeshTemplate.cpp` (the buffers' include, with the D3D9 `buildVertexBuffers` and
  `finalizeMaterials` moved unchanged into `Geom/BundledMeshBuffers.inc`, and `bundledRelease` at the
  start of `destroyMembers`), `Geom/BundledMesh.h` (`m_scene`), `Geom/BundledMesh.cpp`
  (`~BundledMesh` removes the scene instance) and `Geom/BundledMeshDraw.cpp` (the draw's include, the
  D3D9 draw kept in its `#else`). Since M3.12: `Geom/SkinnedMeshTemplate.h` (`m_gpuGeometry`,
  `m_import` and `buildVertexBuffers` and `buildIndexBuffer` overrides), `Geom/SkinnedMeshTemplate.cpp`
  (the technique name handed to the import in `readMaterials`, the buffers' include in place of the
  D3D9 `finalizeMaterials`, kept in its `#else`, and `skinnedRelease` at the start of
  `destroyMembers`), `Geom/SkinnedMesh.h` (`m_scene`) and `Geom/SkinnedMesh.cpp` (`~SkinnedMesh`
  removes the scene instance; the draw's include, the D3D9 draw kept in its `#else`). M4.2 added the
  heightfield's header to `RendDX9/BF2Render.cpp` for its debug view; M4.4 took it out again, the
  world half calling `scene::drawDebugViews`. M5.11 added the water's header (`Water/Water.h`, its
  clock, pass and counts) to `RendDX9/BF2Render.cpp`. M6.3: `GeomMisc/MenuRend/QuadDrawer.cpp` (the HUD draw's include and the
  draw in `flush`), `Geom/NameTagRendererDraw.inl` (the name tags' draw's include; the draws go through
  `ntDrawQuad` and `ntDrawIndexed`, which call the renderer's draws in the D3D9 build, whose
  instructions are unchanged), `RendDX9/FXParameter.cpp` (the texture parameter remembered),
  `RendDX9/Texture.{h,cpp}` (the declarations, and forgetting it in `textureDtor`). M6.9:
  `Geom/SkyDome.cpp` (the flare draw's include, the D3D9 `drawFlare` kept in its `#else`) and
  `RendDX9/BF2Render.cpp` (the flare and glare headers; sky pass 2 does nothing, the flare having been
  drawn in the scene).

## How this is tracked

- [PLAN.md](PLAN.md) lists the milestones, each with its goal, done condition and status.
- `progress/mN-name.md` is a milestone's index, written when the milestone starts: a table of its
  tasks with their status and what each builds on, the milestone's decisions in one line each (the
  full entries are below), its summary and its milestone-wide notes. Task status lives only in that
  table.
- `progress/mN/NN-slug.md` holds one task: its scope, its done condition and its dated notes,
  newest first. Images for the notes sit in the same folder. M0 to M2 predate this split and keep
  their tasks and notes in the single milestone file.
- Tasks are numbered `M<milestone>.<task>` in the order they are worked, for example M0.3. A task
  that no commit cites yet can be renumbered or removed when the plan changes, and every reference
  to it is updated in the same change. Once a commit cites a number, it stays; a dropped task that
  has commits stays in the table as `dropped`.
- Commit messages start with the task ID: `rend M0.3: clear the swapchain each frame`.
  `git log --grep 'M0.3:'` then shows a task's history; the colon keeps M3.1 from matching M3.12.
- When a milestone ends, its index gets a short summary of what was learned and what changed in the
  plan, and its files are not edited afterwards.

## Decisions

Newest last. A decision that replaces an earlier one says so.

- 2026-11-27: Replace the draw layer under the existing engine-facing interfaces, keeping the
  geometry renderers' CPU logic. Rewriting `Geom/` (about 85k lines) is out of scope.
- 2026-11-27: Our own thin graphics layer instead of SDL_GPU, for control over bindless resources,
  synchronization, memory and pipeline caching.
- 2026-11-27: Vulkan first and only, for iteration speed. D3D12 may follow behind the same handles.
- 2026-11-27: Slang for shaders.
- 2026-11-27: A new look instead of retail visual parity. The client is not meant to play
  alongside retail clients, so retail visibility parity is not required either.
- 2026-11-27: The boundary is each geometry renderer's draw function, not the
  RaShader/RenderQueue layer, which M0.1 found too entangled with D3D9. Refines the first decision.
- 2026-11-27: Own Vulkan device from the start, and no D3D9 device in the Vulkan build; unported
  paths log and are skipped. Chosen over sharing DXVK's device through its interop interface,
  which would have kept unported parts drawing during the port.
- 2026-11-27: Slang is pinned to 2026.22.1 and taken from the official Linux x86_64 release
  binary, not built from source (owner decision, M0.5).
- 2026-11-27: VMA 3.5.0 is vendored as its single header, pinned by release tag and checksum, not
  taken from a package or fetched at configure time (owner decision, M0.6).
- 2026-11-27: Textures reach the GPU through a bridge in the D3D9 stand-in: each stand-in texture
  gets a `gfx::Texture` and a bindless index, uploaded when it is filled. Loading code, D3DX and
  `TextureManager` stay as they are; whether `TextureManager` is replaced is decided in M2. Chosen
  over replacing `TextureManager` now, which would not cover Swiff, fonts and video (owner
  decision, M1).
- 2026-11-27: The swapchain stays UNORM and the menu is drawn in gamma space, as authored. A linear
  HDR target under it comes with the 3D scene (M2 or M4) (owner decision, M1).
- 2026-11-27: Static meshes go through our own queue and material system; `RenderQueue` and
  `RaShader` are not used for them in the Vulkan build (owner decision, M2).
- 2026-11-27: Geometry loads straight into pooled GPU buffers read through the bindless table;
  there is no buffer bridge, and the D3D9 stand-in leaves the geometry path (owner decision, M2).
- 2026-11-27: `TextureManager`'s loading is replaced for map content: map textures load straight
  into `gfx::Texture`. The texture bridge stays for Swiff, fonts and video. Settles the open
  question of the M1 texture-bridge decision (owner decision, M2).
- 2026-11-27: The 3D scene draws into a linear RGBA16F target with D32F reverse-Z depth and is
  tonemapped into the UNORM swapchain; the UI draws over it in gamma space (owner decision, M2).
- 2026-11-27: The retail CPU halves stay, and their per-frame half is the known limit of this
  approach. Loading is ours: since M2.6 the load halves fill pooled geometry in a record shared by
  all mesh types, and the GPU data layout can change there without touching retail code. Shaders,
  lighting, the frame's passes and the queue are ours too. What stays retail is the per-frame
  walk: `drawVanilla` and its bundled and skinned counterparts cull, pick a level of detail and
  gather lights for each instance on the CPU and emit one entry per material, so draws are fed
  object by object and GPU culling and indirect draws are out (M2 decision 1). The way out is a
  persistent GPU scene: instances registered once with their geometry and transform, culled and
  drawn from the GPU, replacing the per-frame draw halves while the load halves stay. Until then
  the queue's draw record is keyed by geometry, material and transform source, not by one retail
  entry per material per frame, so a GPU culling pass can fill it later. When the GPU scene comes
  is decided when M4 starts, or earlier if M2.11's frame times show the per-frame CPU walk in the
  16.7 ms budget (owner decision, M2). They did not: in M2.11 the static walk took at most 0.33 ms
  and a whole frame at most 2.0 ms.
- 2026-11-27: The D3D9 draw layer leaves the Vulkan build in a task of its own at the end of M5,
  once nothing draws through it: the 2D halves set their own shader parameters, and
  `BF2_REND_VK_REPLACED` lists the replaced files until the build links without them. Until then
  they stay in the build, and ports add no new dependency on them. Whether the D3D9 stand-in goes
  too is decided in that task. Settles the open question of the M2 plan check (owner decision,
  M2).
- 2026-11-27: The renderer gets its own material system: PBR metal/roughness, shaded in linear space,
  with persistent material instances in a GPU buffer. Retail content is translated into it by an
  import layer when it loads, and only that layer knows retail's technique bits; new content can use
  the material system directly. Retail's look is not matched; the translation is tuned by eye. M2's
  retail-shaped material record (`queue::Material`'s feature bits, `queue::Lighting`, the gamma-space
  retail formulas in `mesh.slang` and `terrain.slang`) is replaced in M3 (owner decision, M3).
- 2026-11-27: A persistent GPU scene comes in M3: instances registered once, culled, LOD-selected and
  drawn from the GPU with indirect draws. The geometry renderers' per-frame draw halves are replaced,
  not ported; their load halves stay as the import layer. Replaces the decision that the retail CPU
  halves stay with their per-frame walk, and narrows the first decision: only the load halves of
  `Geom/` are kept. Game state, physics, animation and the engine-facing interfaces are not touched;
  the engine's bone matrices are uploaded and the meshes skinned on the GPU (owner decision, M3).
- 2026-11-27: The terrain gets its native material in M3, on the retail patch geometry, and its own
  GPU-driven heightfield renderer, drawn from the level's raw heightmaps, in a milestone of its own
  (M4). Chosen over replacing both in M3, which already carries the material system and the scene;
  the material is written against position, normal and texture coordinates only, so the geometry can
  change under it (owner decision, M3).
- 2026-11-27: The end state has no retail draw code and no per-object CPU draw logic: the 2D halves
  draw through the graphics layer directly, and the D3D9 stand-in and the texture bridge leave the
  Vulkan build with the D3D9 draw layer (M7); overgrowth and undergrowth are generated and particles
  simulated on the GPU (M5); point lights are clustered on the GPU (M6). Settles the open question of
  the decision on removing the D3D9 layer (owner decision, M3).
- 2026-11-27: Milestones renumbered: M3 native base, M4 terrain, M5 world complete, M6 new look,
  M7 playable. PLAN.md maps the old numbers that code and closed milestone files still use.
- 2026-11-27: Retail's baked lightmaps are kept as imported inputs until M6, which decides what
  replaces them: retail's lightmaps kept, our own bake tool, or runtime global illumination. Until
  then the lightmap reaches the shaders only as optional per-instance occlusion, shadow and indirect
  inputs that the import layer fills, so the choice does not change the material system (owner
  decision, M3).
- 2026-11-28: Readers of visibility outside drawing (M3.1) get it from the GPU: the culling pass
  writes a visibility bit per instance and the CPU reads last frame's bits without waiting. A CPU
  bounds test is kept only for a reader that needs the answer in the same frame (owner decision, M3).
- 2026-11-28: Draw distance (M6) splits the world by whether it moves. The render view's far plane,
  which the engine reads for its client update radius (`ObjectManager::updateObjects`), stays as
  retail sets it, so game behaviour and its CPU cost do not change. Static content draws further,
  with far representations where needed; moving objects draw to the full-update radius and fade
  there. Raising that radius (`objectManager-cullHandleUpdateOnClientFactor`) is a separate,
  measured choice. The fog is decided in M6 (owner decision, M3).
- 2026-11-28: The layering rule (Rules above): retail structure and behaviour live only in the
  retail layer (the import layer and the engine adapter). Native systems are new, modular designs
  with general inputs, and they take better content than retail's. Retail data that does not fit is
  converted by the retail layer, never worked around in a native system. Generalizes the M3
  material and import-layer decision to every system (owner decision, M3).
- 2026-11-28: Occlusion culling moves from M3 to M6: retail's occluders are sparse and the M3 scene
  is small; it pays once the trees (M5) and longer draw distances (M6) arrive (owner decision, M3).
- 2026-11-28: Trees and the foliage model are M5: every vanilla tree is overgrowth, so no static
  object reaches a foliage model in M3 (owner decision, M3).
- 2026-11-28: The GPU visibility readback (decision of 2026-11-28 above) is not built in M3, since no
  reader outside drawing needs it. If it is built, an answer read without waiting is up to two frames
  old, with two frames in flight. Amends that decision.
- 2026-11-28: Retail techniques are dropped where a native system replaces them; retail data is
  converted. Retail's environment maps are not loaded: the specular ambient cube is captured from the
  scene's own sky at level load, and M6 adds screen-space reflections over it (local probes and ray
  tracing as options). The sky dome is replaced by a physical sky and atmosphere in M6. Retail's
  distance LODs are replaced by levels generated at import with meshoptimizer; the authored LODs the
  engine selects explicitly (weapon states, cockpits) stay as variants. Roughness and metalness come
  from a surface-class table, not from a search for retail gloss. Compact terrain is ported only if
  vanilla uses it. The lightmap's baked sun shadow gives way to cascaded shadows whatever M6 decides
  about baked lighting. CDLOD is the lead candidate for M4's terrain (owner decision, M3).
- 2026-11-29: Skinned meshes are skinned in the scene's vertex shader, through the jointed path of
  M3.11, not by a compute pass into per-instance vertices. The renderer targets mid-budget PCs, so
  ray tracing, the main reason for pre-skinned vertices, is unlikely; vanilla's two-bone blend costs
  little per pass, and a compute pass would cost bandwidth in every pass. A compute pre-pass can be
  added in M6 if the shadow cascades show the cost. Amends the M3.12 scope (owner decision, M3).
- 2026-11-29: M4's terrain takes its heights from the engine's heightmap cluster, which
  `heightmap.con` fills for physics and AI; the retail layer copies them into native height textures,
  so the drawn ground is the physics ground and the heights are not parsed twice. Replaces PLAN.md's
  reading of the raw heightmap files (owner decision, M4).
- 2026-11-29: M4's terrain is CDLOD with a GPU quadtree: a compute walk per view culls the nodes and
  chooses their levels, and one indirect draw of a shared grid draws them. The walk takes a view, so
  M6's shadow cascades reuse it. Normals are computed from the heights on the GPU at load. Settles the
  M3 lead candidate (owner decision, M4).
- 2026-11-29: The native terrain takes world-space layers: whole-terrain textures sampled by world
  position (heights, normals, macro colour, layer weights, variation strength, baked shadow and
  occlusion), and knows no patches or tiles. The retail import stitches the patches' maps, lightmaps
  included, into them. The number of layers is not fixed (vanilla's six are what the import fills),
  and macro colour and variation strength are optional, so content with full PBR layers leaves them
  out. The terrain surface's shading is unchanged; its per-tile inputs are replaced, which amends "M4
  uses it unchanged" in M3.10's scope. A virtual texture can later sit behind the same sampling. The
  height and normal textures are shared resources with a documented mapping for M5's samplers. Far
  terrain waits for M6 (owner decision, M4).
- 2026-11-29: The native terrain's heights are a list of height regions, each a world rectangle
  with its own sample spacing and a priority, its edges on node boundaries. Each quadtree node reads
  the finest region that covers it whole, so one traversal and one draw cover them all. Where regions
  meet, the finer side's edge vertices take the coarser side's spacing and heights, so the edge has
  no cracks. The retail import gives two regions: the primary heightmap, and the secondary ring
  merged into one coarse region over the whole terrain. New content can give one region or several
  (owner decision, M4).
- 2026-11-29: The terrain surface's layer fade takes distances of its own, set by content or the
  quality settings, and no geometry's level of detail sets them: neither retail's culler (M3.10) nor
  the CDLOD ranges. The fade is texture detail, so changing the terrain's level-of-detail ranges does
  not change how the ground looks (owner decision, M4).
- 2026-11-29: The terrain surface's layers fade to far values of their own (a far colour and a far
  roughness per layer, by default the layer's mean colour and its roughness), where M3.10 faded them
  to neutral white, so content without a macro colour does not turn white in the distance. The retail
  import sets far colour 1 and the terrain's far roughness, which keeps M3.10's look. A height region
  states its grid squares' triangle split, which the retail import takes from the cluster. The
  stitched lightmap's shadow channel is temporary, as M3 decision 13 says for meshes (owner
  decision, M4 plan review).
- 2026-11-29: Where height regions meet, the edge takes the coarser side's spacing and the finer
  side's heights: the coarser side's edge vertices take the finer side's heights at their shared
  vertices, and the finer side's edge vertices between them lie on the line between those. This
  replaces "the finer side's edge vertices take the coarser side's spacing and heights": M4.1 found
  the ring's inner edge up to 147 m from the primary's (Midnight Sun), so the old rule would have
  moved the primary's edge that far from the physics ground, where the new one moves it at most
  4.7 m and lets the ring's first cell take the step. The terrain's whole-terrain textures have a
  budget of 64 MB per level, and the layer weights are a texture array of slices of up to four
  layers (the retail import: two BC1 slices of three) (owner decision, M4.1).
- 2026-11-29: The layer weights are a texture array in whatever format the content gives, with a
  table naming each layer's slice and channel, so a slice holds as many layers as its format has
  channels; the weights are normalised (they sum to 1), and the importer normalises them. The retail
  import gives two BC1 slices of three layers, block-copied, because that is how vanilla stores them;
  nothing native assumes BC1 or three per slice. The 64 MB is a target for vanilla's density, not a
  limit: content beyond it goes behind the virtual texture decision 3 allows for, or the quality
  settings scale it down. The quadtree's roots form a uniform grid whose size the native terrain
  chooses so that every region's edges fall on node boundaries; the retail import's regions give
  the sector size. The terrain quality setting is a native quality setting; the retail import does
  not drop layers for it. Each world-space texture carries its own origin and texel spacing. These
  replace the M4.1 entry's weights and budget wording (owner decision, M4.1 review).
- 2026-11-30: The ground's selection runs one thread per quadtree node in a single dispatch per
  view: a node is drawn when it is in the view, every ancestor splits and it does not. Chosen over a
  top-down walk of one dispatch per level, which scales with the visited nodes but needs indirect
  dispatches and 6 to 8 passes per view; the flat pass costs about 0.1 ms even at 350k nodes, and
  the node table would serve the top-down walk unchanged. A child that stays outside its own level's
  range is drawn by its parent as a quarter with a half grid (Strugar's CDLOD), not at its own level
  fully morphed, which would cost 1.5 to 2 times the triangles in each outer ring (owner decision,
  M4.4).
- 2026-11-30: The ground draws with one terrain surface instance per height region; one index
  buffer holds the full and half grids in both triangle splits, drawn as four indirect draws, and
  the morph moves an odd-odd vertex along its region's diagonal. The edge rule is applied per vertex
  (a node's edge vertex looks across its edge and lies on a coarser region's edge as that side draws
  it), with no table built. The import no longer ties the layer fade to retail's culler: the
  surface's default is 35 to 80 m, divided by the view's zoom, and `BF2_REND_VK_TERRAIN_FADE`
  replaces the default for tuning; a native quality module waits until it has more to hold. The
  heightfield's normal textures have mips. `BF2_REND_VK_RETAIL_TERRAIN=1` keeps the retail terrain
  drawable for comparison until M4.6 (owner decision, M4.5).
- 2026-11-30: The Vulkan flavour replaces the retail terrain's translation units with its own terrain
  object (`Adapter/Terrain.cpp`), as M3.7 replaced the object drawer, rather than gating their bodies
  in place: the class `Geom/Terrain.h` declares is defined natively, `Import/TerrainFile` reads what
  the maps and layers need of `terraindata.raw`, and what other code shares of the retail units moves
  into `.inc` files both include. Gating in place would have kept the D3D9 terrain body linked and
  spread the flavour through retail code (owner decision, M4.6).
- 2026-11-30: M5's design (progress/m5-world.md, decisions 1 to 9). Trees are placed, not generated:
  every vanilla tree is a placed object whose collision physics uses, and retail generates
  overgrowth only in the editor; replaces "overgrowth generated on the GPU" in the M3 entries above.
  Trees are persistent GPU-scene instances adopted by an overgrowth adapter, with no vegetation
  system of their own; their far levels thin leaf cards and end in octahedral impostors baked at
  load, a generic last level any mesh may have. The undergrowth is a native scatter system,
  generated each frame in compute from density layers in world space, with no cache unless measured
  to need one. Roads draw into a ground overlay (camera-centred clipmap levels the ground blends into
  its inputs), not as meshes over the ground. Decals are boxes binned into a generic froxel grid,
  which M6's clustered lights reuse, and applied by any surface that accepts them; retail's clipping
  against collision faces is dropped. Particles are simulated, depth-sorted in one GPU sort and drawn
  premultiplied on the GPU. Water is a surface material with refraction from a copy of the opaque
  scene and an optional infinite sea plane. Weather (storms, lightning, rain) is out of scope and
  stays skipped (owner decision, M5).
- 2026-11-30: The GPU scene becomes GPU-resident before M5 builds on it (progress/m5-world.md,
  decision 10; new task M5.2, later tasks renumbered). CPU-written instance data stays (the engine
  owns the game state), but the CPU hands over changes only: no per-frame touch, no CPU bin sizing.
  The GPU culls by view and draw distance, fades, chooses levels and their dithered crossfade, and
  compacts the draws with a prefix sum; compute producers (scatter, mesh particles) write a transient
  instance stream through the same path; transparent parts and particles share one GPU depth sort;
  culling takes a list of views for M6's shadows. Impostors are an ordinary last level. Engine
  queries about particles are answered from CPU emitter state, never by readback. Per-cluster
  culling and a visibility buffer are left to M6 with occlusion: cut-out foliage, most of M5's
  pixels, gains little from a visibility buffer (owner decision, M5 review).
- 2026-11-30: From the review of M5.1's census (progress/m5-world.md, decision 11 and the amended
  6, 7, 8 and 10). The GPU scene's changes come from the objects, not the engine's walk, which
  visits only the camera's frustum: transforms, joints, levels and flags are handed over whether an
  object is in view or not, so other views (M6's shadows) never see stale state, and the hidden flag
  comes from the engine's flags and object tree only. Instances cull by a projected size, with zoom
  and far plane per view, not by a draw distance; the retail adapter converts retail's threshold and
  the overgrowth's view distance; the fade is stateless and retail's rate limit is dropped. The
  cut-out prepass is built (M5.1's overdraw). A decal attached to an instance applies only to that
  instance's pixels, replacing the collision-face clipping, and `DecalObject`'s drawn-last-frame test
  is answered from the GPU visibility bits (the 2026-11-28 decision, first built for it). Particles
  collide with the depth buffer and an owner's plane, may hold to a plane's height, and take the
  sun's visibility. Water reads the depth in place and copies only the colour. The ground overlay
  keeps a coarse whole-terrain level under the clipmap (owner decision, M5.1 review).
- 2026-11-30: Fog and the haze-set draw range stay M6's (progress/m5-world.md, decision 12): the fog
  model, the conversion of retail's fog and view distance, and their tuning are decided with the
  physical sky. M5 leaves two hooks: one air function every native forward surface calls on its lit
  colour (premultiplied for blended draws), unchanged colour until M6, and a range per view, from
  retail's far plane until M6 (owner decision, M5.1 review).
- 2026-11-30: M5.2's draws (progress/m5/02-gpu-resident-scene.md). An indirect draw's argument
  offset and pipeline are recorded by the CPU, so the bins are not laid out by a GPU prefix sum:
  each bin's space is an upper bound kept with the scene's changes and filled by the GPU, and the
  CPU does no per-frame work for it. Blended draws, sorted once on the GPU, are drawn by one
  pipeline that picks the material model per draw, which premultiplied blending allows. The retail
  layer finds the scene's changes by comparing every registered geometry each frame (owner
  decision, M5.2).
- 2026-11-30: M5.2's scene walk checks every object on the map each frame and raised the CPU's
  median over M4.7's, though almost nothing it checks has changed. New task M5.3, before the trees:
  walk only what the engine updates (its update lists) and what its frustum walk visited, keep each
  instance's hidden state between syncs, and re-check the rest round robin (progress/m5/03; later
  tasks renumbered). The engine's frustum walk stays (owner decision, after M5.2).
- 2026-11-30: M5.4's foliage surface (progress/m5-world.md, decision 13): diffuse transmission
  taken from what is reflected, with a slot for a forward lobe M6 may turn on; coverage-preserving
  alpha mips made on the GPU where cut-out textures load; the wind in the shared vertex pull from an
  optional per-vertex weight, two layers (bend about the base, flutter) under a global wind and a
  travelling gust field, this frame's and last frame's in the frame constants; native wind settings
  only, retail's `WindManager` not read (owner decision, before M5.4).
- 2026-11-30: Foliage levels and impostors move after water, as their scope allowed: M5.5's trees
  cost at most 0.26 ms of the scene pass at the median, and the levels pay for M6's draw distance
  and shadow views rather than M5's load. The tasks after the trees are renumbered in work order
  (scatter M5.6 to water M5.11, foliage levels M5.12) (owner decision, after M5.5).
- 2026-11-30: The scatter's shape (progress/m5-world.md, decision 14): a transient stream lists the
  variants its writer may write; instances carry a tint, which the scatter fills from the ground's
  macro colour, with the ground's baked sun and sky as their visibility; each scattered instance
  thins out at its own hashed distance through the scene's dithered cull; generation covers the
  range in every direction and, in the frustum, the range times the square root of the zoom; the
  retail meshes get up normals as volume normals, and `Skew` is baked (owner decision, before M5.6).
- 2026-11-30: The ground overlay (progress/m5-world.md, decision 15) is one clipmap of uniform
  1024² levels from 2 cm a texel out past the view's range, 8 levels and 64 MB for retail's ranges,
  with no separate whole-terrain level (owner decision, before M5.7).
- 2026-11-30: The froxel grid and the decals (progress/m5-world.md, decision 16): tile and slice
  bitmasks over a compacted list of the live items in age order, instead of a fixed list per cell;
  attached decals are placed on the GPU from their instance's transforms; world decals apply only
  to instances that take them (owner decision, before M5.8).
- 2026-11-30: The particles' shape (progress/m5-world.md, decision 17): a ring of the pool per
  emitter instance, spawns counted on the CPU and filled on the GPU; lighting per corner in the
  vertex stage with bent normals; a sort key per particle, neighbouring particle records drawn as one
  draw (owner decision, before M5.8).
- 2026-12-01: The particle import (progress/m5-world.md, decisions 18 to 20): an adapter manager and
  instance replace retail's in the Vulkan build, with retail's templates kept as the import's input;
  systems that emit systems are carriers moved on the CPU by the adapter, each owning a native child
  instance; the native particles gain quadratic drag, prewarm, a speed curve over the emitter's
  duration, an instance time scale, an owner-given velocity, ellipsoid, ring and outward shapes and
  a quad pivot (owner decision, before M5.10).
- 2026-12-01: Water (progress/m5-world.md, decision 8 as amended; progress/m5/11-water.md). Its
  waves come from one FFT spectrum per level in compute, its wind from `Water.con`, each body
  weighting the cascades; the surface stays flat and horizontal until a hull mask allows
  displacement. It is shaded by the shared light model (Fresnel from water's index, the sun's
  visibility; retail's specular is not imported) and blends over the opaque scene by dual-source
  blending with a per-channel transmittance, reading the depth in place: no colour copy and no
  refraction, which replaces the colour copy of the earlier entries. The shore's depth is rebuilt
  from the scene depth, not the heightfield. Water is a bin of the GPU scene drawn in its own pass
  before the blended sort, then stamped into the depth; particle depth collisions ignore points at
  the water's heights. The sea plane ends at the view's range, as the terrain does. Reflections stay the sky cube's until M6 (owner
  decision, before M5.11).
- 2026-12-01: Specular occlusion and retail's gloss as a smoothness mask (progress/m5-world.md,
  decision 11 as amended). Every surface model gives the lighting a specular occlusion, absorbed,
  not given to the diffuse; the standard surface's mask (base, detail or normal map alpha) moves
  roughness and specular occlusion together, replacing `roughnessFromBaseAlpha`. The import reads
  retail's gloss wherever retail does (statics: the detail alpha or StaticGloss; bundled meshes:
  the colour or normal map's alpha or StaticGloss) and converts it through the class tables.
  Horizon occlusion and the foliage's card reflection came first the same day (owner decision).
- 2026-12-01: M6 and M7 swapped (PLAN.md). M6 is the retail finish: everything retail shows drawn
  by the final native systems (cascaded sun shadows with the lightmaps' sun visibility beyond them,
  clustered point lights, height fog converted from `Sky.con`, the flare and glows, anti-aliasing),
  the 2D halves on the graphics layer with the menu staying Swiff, and the D3D9 layer out. The draw
  range ends on a sphere round the camera, not on the projection's far plane, whose flat cut showed
  more at the view's edges. M7 is the new look: our own baked lighting, ambient occlusion,
  reflections, auto exposure, a physical sky and atmosphere, draw distance, occlusion culling and
  the material and water items. Replaces the 2026-11-27 renumbering's M6 new look and M7 playable
  (owner decision, M5 close).
- 2026-12-01: Baked lighting (M7, PLAN.md). Retail's lightmaps are replaced by our own bake, not by
  runtime global illumination: on 2 and 4 km maps baked light is cheap at runtime and the sun is
  fixed per map. The bake stores how much light can arrive (sky visibility, occlusion, the sun's
  bounce), directional as L1 spherical harmonics, never the sun's direct light, which stays at
  runtime; a sparse probe volume with leak prevention lights what has no lightmap, since interiors
  matter. Mappers bake offline on the GPU with a headless mode of the renderer (a command-line tool,
  later BF2Editor); the geometry bake does not depend on the sun, which the mapper places and only
  the sun bake follows. Retail's baked point light is carried into the first bakes, since vanilla
  levels ship no placed lights; maps re-author them later (amended by the point-light decision
  below: the lamps are runtime lights, the red channel only their far fallback). Time of day, weather and volumetrics are
  out of scope, with room left for them. Settles the 2026-11-27 decision's open choice (owner
  decision, M5 close).
- 2026-12-01: Sun shadows (M6). Cascades cover every caster (statics, trees, the terrain, moving
  objects) out to about 150 to 200 m, the reach and the cascades per shadow quality set by the
  shadow task; beyond them the lightmaps' baked sun is the far shadow mask. Retail's green channel is
  the sun's visibility times its cosine (M6.1), so the cosine is divided out for the mask, and the
  terrain's import, which applies it twice today, is fixed with it (owner decision, M6.1).
  Settled before M6.6: the shadow is evaluated in the forward shading by one shadow function that
  every surface, the water, the particles and the overlay call (no screen-space mask, which would
  need a full depth prepass). Each cascade is fitted with a bounding sphere and snapped to whole
  texels, the splits by the practical scheme (about 0.75) with a short first cascade (about 8 m);
  casters up-sun of a cascade are kept by depth clamping, the view's culling dropping its near plane
  (done instead by pulling each cascade's near plane back by the camera's range, M6.6: D32F keeps a
  fraction of a millimetre over that depth, so no device feature is needed).
  The cascades are layers of one D32F array (D16 checked in M6.11). Bias is a normal offset scaled by
  the cascade's texel and a small slope-scaled raster bias. Filtering takes the light's size: a
  penumbra from a blocker search and the sun's 0.53°, falling back to plain PCF where the penumbra is
  under a texel; M6.7's lights reuse the function. Cascades blend over a band at each split, the
  last into the far mask over about 15 m. The overlay's meshes receive the shadow at their world
  position, and the local soldier's third-person body casts as a shadow-only caster where the
  engine keeps it. Per shadow quality: off (the far mask everywhere), low 3 cascades of 1024² to
  150 m, medium 4 of 1536² to 175 m, high 4 of 2048² to 200 m; every cascade redrawn every frame,
  with less frequent far cascades or cached static casters left to M6.11 (owner decision).
- 2026-12-01: Point lights (M6). Every light carries whether it lights lightmapped surfaces. The
  lamps the glow bundles carry are already baked into the lightmaps' red channel, so they light only
  what has no lightmap (vehicles, soldiers, particles), as retail's `affectLightmappedObjects`
  decides; the effect lights (muzzle flashes, explosions) light everything (owner decision, M6.1).
  Amended 2026-12-01 before M6.7: every light lights every surface at runtime, the placed lamps
  included, as the sun's cascades do near the camera; the lightmaps' red channel is used only beyond
  the lamps' fade distance (retail's 100 m light radius), like the sun's far mask. The placed lamps
  cast shadows, since without the bake's occlusion they would light through walls: a cube (a single
  face for a spot) of 128² faces per lamp in a shared atlas, the static casters drawn once when the
  lamp appears and kept, moving casters redrawn only for the nearest lamps they enter, within a
  per-frame budget. Effect lights cast none, as in retail. One light model for lightmapped and
  unlit surfaces, moving objects shadowed by lamps, and M7's bake keeps no direct light (owner
  decision). Amended again 2026-12-01 before M6.7: the effect lights cast shadows too, since they
  now light lightmapped walls and would light through them. One per-frame budget of redrawn cube
  faces serves every light, in this order: the player's own first-person muzzle flash, explosions,
  the nearest third-person muzzle flashes, then lamps a moving caster entered; a light past the
  budget lights unshadowed. Explosions and burning wrecks keep their static faces like the lamps;
  muzzle flashes may use 64² faces and leave out the shooter's own soldier and weapon (the
  first-person meshes never cast). Effect lights reach the whole draw range. The model is physical:
  inverse-square falloff windowed to retail's outer attenuation, sphere lights sized per source
  (centimetres for a flash, the fireball for an explosion), the sun's BRDF, a smooth spot cone and
  shadow penumbras from the light's size. Intensities are in candela, calibrated to retail: each
  light matches retail's illuminance relative to the sun's conversion (`scene::retailLux`) halfway
  through its range, checked by measured luminance, not by screenshots, so retuning the exposure,
  the tonemap or the sun keeps the lights in step. Real-world intensities would leave lamps and
  muzzle flashes invisible against 80,000 lux of sun on vanilla's all-daytime levels; they move to
  M7 with auto exposure, where interiors and night (the expansion's night levels, time of day)
  need them (owner decision).
  Settled before M6.7: the cube faces are local views, apart from the cascades' depth views. All of
  a frame's faces are culled in one batched dispatch (the light's sphere, then each face's frustum),
  with the level of detail and the range taken from the light's position and no fades, so a cached
  face does not depend on where the camera stood; faces draw into atlas viewports with a guard band so
  the filter never crosses a face's edge. An instance is settled once its transform has not changed
  for about a second (the CPU sees every change through `setTransform`); a light's cached faces hold
  its settled casters, and a cached caster that moves, hides or goes away has the faces its old and
  new bounds touch redrawn once, and again once it settles (M6.11 may reuse this for the far
  cascades). A face with moving casters this frame gets a live slot in the same atlas: the cached
  slot copied in and the movers drawn over it, the shading reading the live slot. Lamps stay in the
  runtime list while their sphere reaches within the fade distance (100 m); each pixel weights their
  light by a fade from its own distance and the lightmaps' red channel by its complement (a light's
  baked-fallback flag and a frame fade distance, natively). A lamp's static faces are drawn when it
  comes within about 120 m, from a budget of first draws of their own, nearest first, so they are
  ready before it fades in; spawning and loading draw the whole ring at once. Filtering is M6.6's
  shadow function with fewer taps (8 search, 12 filter), the search skipped where the widest penumbra
  is under two texels; particles take one comparison per light. The ground is not drawn into the
  faces (it rarely hides a light within its few metres; N·L darkens what faces away; missed: a flash
  just behind a ridge lighting the far slope). A local view leaves out up to four instances (a
  muzzle flash's shooter and weapon, found by the adapter through the light's parents). The overlay
  finds its lights at its world position in the scene camera's grid. The light list is uploaded from
  the CPU each frame and binned like the decals, 512 at most; a spot wider than 90° takes a whole
  cube. Per lighting quality (retail's 0 to 3, wired in M6.12): low, the lamps from the red channel
  everywhere and no effect lights (as retail's low); medium, lamps at runtime with 64² faces, effect
  lights to 100 m, a 2048² D32F atlas, 8 faces redrawn a frame; high, 128² faces, effect lights to
  200 m, a 4096 x 2048 atlas, 24 faces; ultra, 128² faces, effect lights to the draw range, a 4096²
  atlas, 48 faces. The numbers are M6.11's to tune (owner decision). Settled in M6.7: the live slots
  are a small atlas of their own (the budget's slots), so the copy is a draw from one atlas into the
  other; each atlas has one face size, so muzzle flashes take the quality's; the placed lamps are told
  by `castsStaticShadow` (the content marks every light dynamic), and a lamp's fixture is left out of
  its faces as a flash's carriers are. Amended 2026-12-02 after M6.7's cost check (owner decision):
  every lit material gets an unlit pipeline without the light walk, and the culling passes send what
  no listed light reaches to it, since the walk's registers cost the scene pass 1.5 to 2 ms with no
  light in view; reading the frame constants from a uniform buffer, which may lower every shader's
  registers, is M6.11's.
- 2026-12-01: Fog (M6). Each level's fog is an exponential height fog fitted so that it reaches 50 %
  and 90 % at retail's depths (M6.1's table); the sky takes the fog towards the horizon (owner
  decision, M6.1).
  Settled before M6.8 (2026-12-02): the fog is a density and a start distance per level, which
  match both depths exactly on 19 of the 21 levels (retail's cubic walls become a late start:
  Dalian Plant 439 m, FuShe Pass 292 m). Songhua Stalemate and Highway Tampa, whose retail fog jumps
  to a 70 % haze and holds it, start at 0 and match the 90 % depth (how far one sees), their near
  haze lighter than retail's (50 % at 53 m and 79 m against 22 m and 46 m). The density falls by e
  every 300 m above the level's median ground height and rises below it, one scale height for every
  level, tuned in M6.8; the fit holds at that height. The fitted fog still lets 2 to 9 % through at
  the view distance, so its transmittance is scaled to 0 over the last 15 % of the range: the range
  ends in full fog, whatever the height, rather than by fading the geometry out. The projection's far
  plane moves to twice the range (reverse-Z, so no precision is lost); the sphere cull stays. The sky
  takes the height fog at the range's distance in its direction, full fog colour at the horizon
  easing off over the first few degrees, so the range's end meets it without a line. The fog colour
  is converted as the sky's colours are (to linear, times the environment's intensity and the
  exposure), and a small forward lobe of the sun's colour, one strength and sharpness for every
  level, is added where the fog is thick. Under water the water fog, fitted the same way and with no
  height falloff, blends in over the first 10 m below the surface. The engine's far plane and the
  CPU's readers of retail's fog (the name tags, the AI's view distance) are unchanged (owner
  decision).
  Amended in M6.8 (2026-12-02): the sky takes the fog in a band above the horizon only, full fog
  colour at the horizon easing to the sky's own colour over about 10 degrees, not the height fog over
  the range, which washed Dalian Plant's clouds out to about 20 degrees (owner decision).
- 2026-12-01: Post-production (M6). The TV view and the shell-shock blur, the only modes vanilla
  reaches, are ported; the expansion's night vision, flashbang and gas mask are dropped, logged and
  refused (owner decision, M6.1).
- 2026-12-01: Frame budget (M6). The test harness runs at 1920x1080, and M6 targets 100 fps there on
  the test machine (RTX 2060): a Release frame of at most 10 ms at the 95th percentile. Its maps are Dalian Plant, FuShe
  Pass and Strike at Karkand, as before, and Dragon Valley as the heavy one: the densest level (1,703
  statics, 1,548 trees), a 500 m view and 16 placed lamps. Kubra Dam (the longest view and the lowest
  sun) was chosen first, but its archive has no single-player AI data, so it cannot be hosted as
  single player (M6.2) (owner decision, M6.1).
- 2026-12-01: Anti-aliasing (M6). Three settings: off, SMAA (a post filter on the tonemapped image)
  and temporal anti-aliasing (projection jitter, motion vectors from every opaque pass, a history
  resolved with a neighbourhood clamp, a mask for what has no motion vectors). No MSAA: every pass
  that reads depth or the scene would need a multisample path, and it leaves the shading's aliasing
  (highlights, foliage) as it is. Retail's sample counts map onto the three in the video options
  (owner decision, M6.1). Amended 2026-12-01 after M6.4: a fourth setting, SMAA T2x (SMAA on a
  two-frame jitter with the reference's temporal resolve), and a sharpening after both temporal
  settings (owner decision).
- 2026-12-02: The flare and the glows (M6.9). One native glare-sprite system draws both: a sprite is
  a world point or a direction at infinity with a texture, a size (metres, or an angle at infinity),
  an emissive colour, a test radius, an optional fade by its angle from the view's axis and a fade
  time. Its visibility is found on the GPU: one compute pass after the opaque and water depth takes
  32 samples of the depth in a disc of the test radius around each sprite's projected centre (a
  sample is visible where the depth lies beyond the centre pulled one test radius towards the
  camera, or for a sprite at infinity where it sees sky; off-screen samples are left out, none on
  screen is 0), and moves a persistent visibility towards that share with a time constant of about
  0.1 s; no readback, no query. All sprites draw in one instanced additive draw after the
  transparent bucket, billboarded in the vertex shader, without a depth test, scaled by their
  visibility and fade, through the air hook (the sky's horizon band for one at infinity). The retail
  layer converts the sun flare (retail's placement, texture and view-angle fade, in the sky's units,
  hidden under water) and the bundled meshes' `alpha_one` glows (each quad's texture and size, a
  test radius of a tenth of its size, as bright as the unlit additive particles), instead of an
  additive alpha mode in the material system with glow meshes re-posed to face the camera every
  frame, as the task first planned (owner decision).
- 2026-12-02: Post-production and exposure (M6.10). The retail layer replaces retail's
  post-production object in the Vulkan build: it registers the `PostProductionFrameWork` singleton
  with the calls the engine makes (the vehicle HUD's TV values, the console's, the fog and water fog
  state), listens for the tinnitus event (`ECGameLogic` 13) and drives native screen effects with a
  new look, not retail's. A concussion, on the light after the temporal resolve and before the
  tonemap, in its own target: the bloom chain's levels mixed in towards the edges, a slight double
  image, drained colour and a vignette, from one frame (no frame history, which would fight the
  temporal anti-aliasing). A camera feed, on the picture after the anti-aliasing and before the HUD:
  monochrome with a tint, shader-made grain, scanlines, a rolling tear and dropout, free when off. A
  half-resolution dual-filter bloom chain, energy-conserving and mixed in at a few percent before
  the tonemap, brought forward from M7 because the flare, glows and flashes read flat without it and
  the concussion shares it. The tonemap stays AgX with its look (slope, offset, power, saturation)
  tuned for a good look on every level rather than retail parity (over plain AgX, flat and
  desaturated, and Khronos PBR Neutral, weaker on the bright range M7's auto exposure brings); one
  global EV100, a level's own only if it needs it (owner decision).
- 2026-12-02: Frame budget (M6.11). Met with three changes, no feature cut: the frame constants are
  read from uniform buffers (the bindless table's binding 8 covers the transient blocks in 256-byte
  steps; lit surface shaders went from about 254 registers to 128), the ground's terrain blocks are
  copied into a uniform buffer each frame and every ground node draws through the lit pipeline, and
  the ground draws after the GPU scene's opaque bucket so it is not shaded under what covers it. The
  owner swapped M6.11 and M6.12 first, so the video options wire the tuned qualities. Short budget
  views (`--suite budget`) are for comparing builds; the fly-overs and the firefight stay the check.
- 2026-12-03: Video options (M6.12). Only what the menu already offers is mapped; the movie is not
  edited (new entries would need it). The anti-aliasing list offers the four settings under existing
  localisation keys: Off, Low (SMAA), Medium (SMAA T2x), High (temporal). Dynamic light 2 and 3 both
  give the lights' high quality: ultra is outside the measured frame budget and stays a test setting.
  A set environment variable pins its setting over the menu, so harness runs stay reproducible
  (owner decisions).
- 2026-12-03: The session (M6.13) dropped: the owner tested networked play with bots by hand. The
  close keeps a single-player reload.
- 2026-12-03: D3D9 out (M6.14 to M6.18). The removal is split into five tasks, each leaving the
  build working: the renderer owns the device (the stand-in no longer creates or presents it), the 2D
  halves set their own state, code-made textures are `gfx::Texture`s, loading creates no D3D9
  resource and compiles no effect, and the link drops the stand-in. Retail files whose device side
  moves (`RendDX9Init`, `BF2Render`) are replaced by a retail-layer adapter with their other bodies
  shared through `.inc` files, as in M5 and M6.10, not given `#if BF2_REND_VK` arms. The goal is
  link-clean: no D3D9 object, stand-in, forwarding layer, D3DX or effect compiler in the Vulkan
  build, which compiles against our own `Platform/Gfx/D3D9Subset.h` and so needs no DXVK; the shared
  retail headers keep their plain D3D types. The Vulkan build then needs no warm effect cache. The
  debug and editor drawers log and refuse. Each task is checked on the scripts its paths reach;
  every script runs at the link (owner decisions).
- 2026-12-03: 2D state (M6.15). `Draw2D` keeps a small current clip: the target, the viewport, the
  scissor and the stencil clip (off, writing mask N, inside mask N), which the retail layer sets
  where retail sets the D3D9 state, so the fonts Swiff flushes keep its mask, scissor and viewport;
  the blend, cull, alpha test and depth come with each draw. The shipped bodies that set D3D9 state
  (Swiff's mask trio and display blocks, the movie's and loading screen's frame, `QuadDrawer`'s
  flush) move into the Vulkan draw halves, keeping their order and side effects; the state manager
  forwards nothing. The halves' vertex buffers become CPU rings of the same size (the font ring
  reuses earlier frames' vertices), copied into the frame's memory at each draw. The loading screen
  and `OverlayTexture` get draw halves if a script reaches them; `FSQuadDrawer`, with no native
  caller after M6.10, logs and refuses (owner decisions).
- 2026-12-03: Code-made textures (M6.16). The light manager's start-up textures (shadow targets,
  specular LUTs, the small and normal cubes) leave with M6.16 rather than M6.17, since the texture
  manager's creation, which they share with the name tags' atlas, becomes the renderer's own and the
  light manager works on them with D3D9 and D3DX; render-target and depth-stencil textures through
  the texture manager log and refuse. Swiff's image files are decoded natively (libpng, libjpeg, our
  own TGA, BMP and DDS readers), not through the D3DX layer (owner decisions).
- 2026-12-03: Load paths (M6.17). The cut is at the draw layer's entry points: the retail layer
  answers the shader manager, the effects, the Ra effect manager, `Ra::getShader` and the buffer
  manager itself. Effects are name-only, with stable parameter and technique handles and a log when
  one would begin a pass; buffers are CPU memory; no Ra shader is built. The mesh templates' `.mfx`
  permutation lists and quality masks go: no `.mfx` is read, and every quality level keeps every
  feature bit. The start-up effects leave in M6.17 too, so M6.18 is only the link (owner decisions).
- 2026-12-03: The link (M6.18). The compiler proves that nothing calls a D3D9 device: in the Vulkan
  build `D3D9Subset.h` declares `IDirect3D9` and `IDirect3DDevice9` without methods (and
  `D3DX9Subset.h` no D3DX function), so every remaining call is converted or refused where it stands.
  Without the device and D3DX no other D3D9 object can exist, so the other interfaces keep their
  methods and the null-guarded releases on them stay as shipped; making every interface method-less
  was weighed and not taken (owner decision).
