# M3: Native base

Goal and done condition: see [PLAN.md](../PLAN.md).

Each task has a file in [m3/](m3/) with its scope, its done condition and its notes. Status lives
only in the table below: `todo`, `active`, `done` or `dropped`. Tasks are listed in the order they
are worked; "After" names the tasks whose results each one builds on, as its scope states, so a
task can move as long as those come first.

## Tasks

| ID    | Task                                                         | Status | After      |
| ----- | ------------------------------------------------------------ | ------ | ---------- |
| M3.1  | [Per-frame census](m3/01-frame-census.md)                    | done   |            |
| M3.2  | [Content census](m3/02-content-census.md)                    | done   |            |
| M3.3  | [Material system](m3/03-material-system.md)                  | done   | M3.2       |
| M3.4  | [PBR shading baseline](m3/04-pbr-baseline.md)                | done   | M3.3       |
| M3.5  | [Retail import: static meshes](m3/05-static-import.md)       | done   | M3.3, M3.4 |
| M3.6  | [GPU scene](m3/06-gpu-scene.md)                              | done   | M3.1, M3.5 |
| M3.7  | [Engine adapter](m3/07-engine-adapter.md)                    | done   | M3.6       |
| M3.8  | [Generated levels of detail](m3/08-generated-lods.md)        | done   | M3.5       |
| M3.9  | [GPU culling and indirect draws](m3/09-gpu-culling.md)       | done   | M3.6, M3.8 |
| M3.10 | [Terrain material](m3/10-terrain-material.md)                | done   | M3.3       |
| M3.11 | [Bundled meshes](m3/11-bundled-meshes.md)                    | done   | M3.4, M3.7 |
| M3.12 | [Skinned meshes](m3/12-skinned-meshes.md)                    | done   | M3.7       |
| M3.13 | [Close](m3/13-close.md)                                      | done   | all        |

## Decisions

Owner decisions of 2026-11-27 and 2026-11-28. The full entries, dated, are in the
[README's decisions](../README.md#decisions); tasks cite them by number.

1. **A native material system with a retail import layer.** PBR metal/roughness, shaded in linear
   space. Retail content is translated when it loads, and only that translation knows retail's
   technique bits. Retail's look is not matched.
2. **A persistent GPU scene in M3.** The per-frame draw halves are replaced, not ported; the load
   halves stay as the import layer. Game state, physics, animation and the engine-facing interfaces
   are not touched; the engine's bone matrices are uploaded, not recomputed.
3. **Terrain shading now, terrain geometry in M4.** The material takes only position, normal and
   texture coordinates, so M4 does not change it.
4. **Visibility for readers outside drawing comes from the GPU.** The culling pass writes a bit per
   instance, read a frame late without waiting; a CPU bounds test only for a reader that needs the
   same frame. Amended by M3.1 and M3.2: no reader needs it in M3, so the bits are not built. If
   they are, an answer is up to two frames old, with two frames in flight (`Gfx/DeviceImpl.h`).
5. **The layering rule** (README, Rules). Retail structure and behaviour live only in the retail
   layer: the import layer and the engine adapter (M3.7). Native systems are new, modular designs
   with general inputs; retail data that does not fit is converted, never worked around.
6. **Occlusion culling moves to M6.** Retail's occluders are sparse and the M3 scene is small; it
   pays with the trees (M5) and longer draw distances (M6). The scene and the culling pass leave
   room for two-phase culling.
7. **Trees and the foliage model are M5.** Every vanilla tree is overgrowth (M3.2).
8. **Retail environment maps are dropped.** The levels' `Envmaps/EnvMap0.dds` is not loaded; the
   specular ambient cube is captured from the scene's own sky at level load (M3.4). M6 adds
   screen-space reflections over it, local probes where the sky is wrong, and ray tracing as an
   option.
9. **The sky dome is dropped.** A physical sky and atmosphere with clouds replaces it in M6. Until
   then the M2 dome draws as it does, and no new work builds on it.
10. **Retail's distance LODs are dropped.** Levels are generated at import with meshoptimizer and
    selected by projected error (M3.8). The authored LODs the engine selects explicitly stay as
    variants drawn as authored.
11. **Roughness and metalness come from a surface-class table.** Retail gloss is a specular-strength
    mask, so any conversion is a guess. Materials are classed by their texture paths and tuned by
    eye; metalness is 0 except for bare metal. Static content is not searched for gloss; the bundled
    meshes' gloss in the colour map's alpha varies roughness within the class's range.
    *Amended 2026-12-01 (progress/m5-world.md, notes):* retail's gloss is read as a smoothness mask
    wherever retail reads it (the static detail map's alpha or StaticGloss; the bundled colour or
    normal map's alpha or StaticGloss) and moves roughness and specular occlusion together within
    each class's range; every class also sets a specular occlusion.
12. **Compact terrain is ported only if vanilla uses it** (M3.10).
13. **The lightmap's sun shadow is temporary.** It gives way to cascaded shadows whatever M6 decides
    about baked lighting; only the occlusion and indirect channels can stay.

## Summary

M3 is done. Static, bundled and skinned meshes draw from a persistent GPU scene with native PBR
materials (metal/roughness, linear), which the retail import layer builds when the content loads.
They are culled and LOD-selected on the GPU and drawn with indirect draws. An engine adapter
replaces the `ObjectDrawer`, so no retail draw half, sort or occluder runs for meshes. Levels of
detail are generated at import. Soldiers are skinned in the scene's vertex shader from the engine's
bones. The terrain draws with its own material on the retail patches. Dalian Plant, FuShe Pass and
Strike at Karkand fly over validation-clean with synchronization validation, a map reload leaves
the scene empty and draws again, and in Release no frame on the paths reaches 16.7 ms: the
worst is 12.8, and the 99th percentile at most 1.5 (M3.13).

What was learned and what it changes:

- **Retail behind one layer.** The layering rule held. Retail structure lives in the import layer
  and the adapter. The scene, the materials, the levels of detail and the culling take general
  inputs. Retail data that did not fit was converted where it is read, for example object-space
  normal maps to tangent space and authored LODs to variants, rather than carried into the native
  systems.
- **Frame cost.** The GPU scene moved the per-frame cost off the CPU, as planned: the median CPU time
  is where M2.11's was, with three mesh types more. The GPU time is about 2.5 times M2.11's, and
  still about 1 ms at most at 1280x800 on an RTX 2060. Neither forces work ahead of M4.
- **One-off frames.** The CPU's worst frames are now single frames of 10 to 12 ms: the first sight of
  soldiers in the adapter, and one frame in the scene's culling pass early in a fly-over. They are
  recorded with their timing items (`cpu:world`, `cpu:gpu scene cull`, new in M3.13) but not
  explained; M6's frame budget is where they matter.
- **Load cost.** Generated levels of detail cost about 0.9 ms a mesh at load, 3 to 7 % of a warm
  load, so they stay uncached.
- **Compact terrain.** No vanilla level that loads in single player uses it (19 of 22 checked), so
  the compact arm stays unported. M4 replaces the patch geometry anyway.
- **Fly-over limits.** The engine's far plane limits what a fly-over can show. Karkand's view
  distance is 140 m, and high overviews draw nothing. M6's longer static draw distance (PLAN.md)
  changes that, and the fly-overs will need new views then.
- **Still missing**, all planned: trees, undergrowth, roads, decals, particles and water (M5); fog,
  shadows, the physical sky and the rest of the new look (M6); the HUD and the D3D9 layer's removal
  (M7).

## Notes

Milestone-wide notes. Each task's notes are in its own file.

### 2026-11-28 — Plan reformatted

The tasks were renumbered into work order and split into one file each; the struck occlusion task
was removed, since PLAN.md's M6 carries it. Old to new: M3.12 → M3.2, M3.2 to M3.5 → M3.3 to M3.6,
M3.13 → M3.7, M3.14 → M3.8, M3.6 → M3.9, M3.8 to M3.11 → M3.10 to M3.13, M3.7 removed. The notes
were updated to the new numbers. The commit subjects were reworded to match; their bodies keep the
old numbers.

### 2026-11-27 — M3 plan

Starting points, from M2 and a first read (nothing run yet; M3.1 checks it):

- What M2 leaves that this milestone replaces: `queue::Material` and `queue::Lighting`
  (`Queue/Queue.h`) are RaShaderSTM's feature bits and retail's static-mesh, leaf and trunk
  lighting; `mesh.slang` and `terrain.slang` light in gamma space with retail's formulas (twice the
  light times the colour); material records are rebuilt every frame, keyed by the retail material
  object; draws come from the per-frame walk (`drawVanilla`). The graphics layer, the geometry pool
  with vertex pulling, `mesh::Geometry`, the bindless table, the HDR reverse-Z scene, the load
  halves and the tooling stay.
- `ObjectDrawer` (`Geom/ObjectDrawer.h`) is in the renderer image. `ObjectManager` fills its two
  object vectors by reference (`getObjectVector`), so the engine side shares that structure; whether
  anything outside drawing reads the visible set is the first question for M3.1.
- The raw heightmaps M4 needs are in each level's `server.zip` (Dalian Plant:
  `HeightmapPrimary.raw`, 2,101,250 bytes, a 1025 by 1025 grid of 16-bit heights, and eight
  `HeightmapSecondary_*.raw`). Whether the client mounts `server.zip` and how the heights are
  scaled is checked when M4 starts.
- Milestone numbers changed (PLAN.md): log lines such as `scene::skip(..., "M3")` still use the
  old numbers until their code is next changed.
