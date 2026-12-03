# OpenRefract Platform

OpenRefract Platform is an open game engine that runs Battlefield 2's content on modern systems
and is meant to outgrow it. It started as a fork of OpenBF2, a source reconstruction of the
Battlefield 2 1.50 engine, and keeps that engine as its working base. Its own systems are new
designs: they take BF2's levels, meshes, textures and scripts through a separate import layer, and
are built to take better content than BF2 ever shipped.

Battlefield 2 itself is not included. You need your own copy of the game to play its content.

## Why a fork

A faithful reconstruction tries to behave exactly like the 2005 engine, down to its bugs, layouts
and wire format, so that it can replace a retail server or client in a mixed game. That goal limits
how far the engine can change: every improvement has to be argued against the original.

OpenRefract drops that goal and keeps one promise instead: **retail Battlefield 2 content loads and
runs.** The network protocol, the server, the client, the editor and every engine system are free
to change. In exchange, OpenRefract does not play with retail clients or retail servers.

## How it is organised

The engine is split along one line, the **layering rule**:

```
  retail BF2 content            .con / Python scripts, meshes, textures, levels, effects
          │
          ▼
  ┌─────────────────┐
  │  retail layer   │           the only code that knows BF2: reads its formats, technique
  └────────┬────────┘           names and conventions, converts them into native data
           ▼
  ┌─────────────────┐
  │ native systems  │           renderer, scene, materials, terrain, audio, UI, networking:
  └─────────────────┘           designed from scratch, data-driven, general inputs
```

A native system never carries a flag or special case for retail data; the retail layer converts
whatever does not fit. The test is simple: if a piece of code would exist without BF2 content, it
must not mention BF2. That keeps the native systems ready for new content and new games, and keeps
everything BF2-specific in one replaceable place.

Most of the tree is still the inherited engine. It is treated as working legacy code: it is changed
when a task needs it, and replaced system by system as native ones arrive.

## Where it stands

**Inherited from OpenBF2** (its 0.3.0 release candidate, November 2026): a playable game on the
reconstructed engine.

- Clients for Linux (SDL3 with DXVK Native), Windows x64 and macOS (Metal).
- Dedicated servers for Linux x64 and Windows; an editor for Windows.
- The Flash menus on a recovered SwiffPlayer, voice chat, demo recording and playback, Python game
  logic through the embedded interpreter, and the native AI.

**In development**: a new Vulkan renderer on the `rend-vk` branch, which replaces the Direct3D 9
draw layer entirely.

- Its own thin graphics layer on Vulkan 1.3 (dynamic rendering, bindless descriptors, timeline
  semaphores) and shaders written from scratch in Slang.
- A GPU scene: meshes registered once, culled, LOD-selected and drawn with indirect draws, using
  physically based materials that the import layer builds from retail content.
- A GPU heightfield terrain, scattered undergrowth, clustered decals and point lights, compute
  particles, cascaded shadows and its own post-processing.
- Done so far: every effect a retail session draws is drawn natively, with no Direct3D 9, D3DX or
  DXVK left in that build. Next is a new look: baked directional lighting of its own, aimed at
  mid-range PCs without ray tracing at runtime.

Its design and progress are in `docs/subsystems/renderer/` on that branch.

## Repository map

| Path | Contents |
| --- | --- |
| `Code/BF2/` | The engine: `Game`, `Scene`, `Physics`, `Animation`, `AI`, `Menu`, `Sound`, `IO`, `Core`, `Math`, `Platform`, and the renderer (`RendDX9`, `Geom`, `GeomMisc`, `RendMisc`) |
| `Code/BF2/External/` | Third-party code with its own licences: Python 2.3, gameswf, GameSpy SDK, Speex, Ogg/Vorbis, expat, zlib, meshoptimizer, Dear ImGui and others |
| `Code/*Abi/`, `Code/StaticPlugins/` | The boundaries between the engine and its plugin images (renderer, audio, movie player, AI, voice) |
| `Code/Tools/BF2Editor/` | The level editor |
| `Code/Tests/`, `Code/Build/` | Checks, test harnesses and build helpers |
| `tools/` | Development and release tooling |
| `docs/` | Documentation: decisions, subsystem plans, the retail layer, and the inherited OpenBF2 guides in `docs/heritage/` |

## Building

The engine builds with CMake presets: `linux-client` (the Linux client), `linux-x64` (Linux
dedicated server), `msvc-x64` and `msvc-x86` (Windows), `macos-universal` and `macos-x64`. A Linux
client build looks like this:

```sh
cmake --preset linux-client -B out/build/linux-client \
      -DBF2_DXVK_ROOT=<DXVK Native> -DBF2_FX_NATIVE_DEPS=<native effect dependencies>
cmake --build out/build/linux-client --target bf2_client
```

Until OpenRefract has its own build guide, the dependencies and every platform's steps are in the
inherited [build guide](docs/heritage/building.md) and the
[Linux Vulkan client](docs/heritage/linux-vulkan-client.md) guide. A successful build is not yet a
working game: say what a run actually reached (start, menu, level load, join, play).

## Contributing

Read [AGENTS.md](AGENTS.md) first. It is the working policy for people and coding agents alike: the
layering rule, how architecture decisions are made and recorded in `docs/decisions/`, how inherited
code is treated, the rule that unfinished code fails loudly instead of pretending to work, and what
a change must validate. The [documentation index](docs/README.md) explains where everything else
goes.

## Origins and licence

OpenRefract Platform is derived from [kr4uzi's OpenBF2](https://github.com/kr4uzi/OpenBF2), itself a
fork of the original [OpenBF2](https://github.com/B2BF/OpenBF2) project. Their authors keep the
copyright of their work, and their history is preserved in this repository. OpenRefract is
distributed under the same [GNU General Public License v3.0](LICENSE).

Battlefield 2 is a trademark of Electronic Arts Inc. OpenRefract Platform is not affiliated with or
endorsed by Electronic Arts or DICE.
