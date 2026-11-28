# M3: Native base

Goal and done condition: see [PLAN.md](../PLAN.md).

Status: `[ ]` todo, `[~]` in progress, `[x]` done (commit), `~~struck~~` dropped.

## Tasks

- [ ] **M3.1 Per-frame census.** Before designing the scene, find out how the engine drives the
  renderer each frame and what it expects back. Read and trace: how `ObjectManager` fills the
  `ObjectDrawer`'s visible and draw sets, `updateVisible`, `draw`, `submitObjectTree` and the
  geometry calls they make, where each instance's transform comes from and when it changes; when
  geometry instances are created and destroyed (templates' instance creation, object
  destruction, map unload); which instances never move. List every reader of the CPU visibility
  outside drawing (`getObjectVector` and the like: animation, LOD, sound or game code that asks what
  is visible), and whether the vectors are the engine's input to the renderer or a result it reads
  back. Readers outside drawing still need their answer once the GPU culls. The default is the
  culling pass's per-instance visibility, read back a frame late without waiting (decision 4); a
  cheap CPU test on bounds is kept only for a reader that needs the answer in the same frame.
  Retail's walk is not kept for them. For each reader, where its answer comes from: the engine's own
  distance or relevance test (as `Emitter::handleVisualUpdate` stamps `m_visibleFrame` from the view
  distance), which stays as it is, or the renderer's culling, which then gets its answer as decision
  4 sets out. The renderer's own readers, such as the streaming release that frees a template's device
  resources from its instances' draw and visibility stamps (`BF2Render.cpp`), are replaced by the
  GPU scene. For bundled meshes, how their parts' transforms arrive (wheels, turrets, doors); for
  skinned meshes, where the bone matrices are, when they are final for the frame, and whether the
  engine computes them (or picks an animation LOD) only for instances the renderer marked visible;
  the first-person queues' own projection. Result: the scene's registration and update hooks, how
  readers outside drawing get their visibility answer, and revisions to the tasks below.
- [ ] **M3.2 Material system.** The native material system (decision 1). A small set of shading
  models, each with a typed parameter block: standard surface (PBR metal/roughness), foliage, and
  terrain; water, particles and decals are reserved for M5. Material instances are persistent:
  created when content loads, kept in a GPU material buffer with bindless textures, freed when the
  content unloads, never rebuilt per frame. The parameter layouts are written once and shared by C++
  and Slang (generated, or checked by reflection when the pack is built), not kept in sync by hand.
  Pipelines are one per shading model and pipeline state (blend, cull, depth), made when a level
  loads. Everything is shaded in linear space. Whether new content gets a material file format of
  its own is noted here and decided later; the instance structure must not depend on retail's.
  Result: a README section, `Code/RendVk/Material/` and the shader modules.
- [ ] **M3.3 PBR shading baseline.** The standard surface and foliage models: base colour, normal
  map (the tangent stream retail meshes carry), roughness and metalness, the sun as a directional
  light, ambient from the sky's colours, and occlusion and shadow inputs that the import layer can
  feed from baked data. An exposure and a standard filmic tonemap replace the clamp, so PBR output is
  viewable; M6 settles the look. The sky moves into the same light units so it sits with the scene.
  Checked against a reference (a furnace test and a few known materials), not against retail.
- [ ] **M3.4 Retail import: static meshes.** The import layer for static meshes (decision 1): at
  template load, each retail material (its technique key, textures and alpha mode) becomes a
  native material instance. Base, detail, dirt and crack layers are composited into the standard
  model's inputs, sRGB colour is decoded to linear, roughness is derived from the specular or gloss
  data retail stores, leaves and trunks become the foliage model. The baked lightmap's channels
  become the instance's occlusion and shadow inputs, through its atlas offset. These inputs are
  optional per instance and no material reads the lightmap itself, so M6 can replace the baked
  lighting (README, decisions) without touching materials. The translation is
  tuned by eye on several maps; retail's look is not matched. The retail-shaped parts of the M2
  queue (`queue::Material`'s feature bits, `queue::Lighting` and the retail formulas in
  `mesh.slang`) leave the build.
- [ ] **M3.5 GPU scene.** The persistent scene (decision 2): instances registered once with their
  geometry, material instances per part, bounds, levels of detail and transform, in GPU buffers;
  registered and removed through the hooks M3.1 found; static instances never touched again,
  moving ones update only their transforms each frame. Static meshes move onto it, and their
  per-frame draw walk (`drawVanilla`) leaves the Vulkan build, keeping only what M3.1 found the
  engine reads. A map unload empties the scene; the reload script checks it.
- [ ] **M3.6 GPU culling and indirect draws.** A compute pass culls the scene's instances against
  the frustum and picks their level of detail, then writes the draws per pipeline, drawn with
  indirect count draws. The transparent bucket's order (back to front) is solved here: sorted on the
  GPU, or a small CPU list if M3.1 shows it stays small. Statistics of instances, draws and
  triangles come back for the timing file. The cull distances are the pass's own parameters, set to
  reproduce today's in M3; M6 sets the draw distance with the fog (PLAN.md).
- [ ] **M3.7 Occlusion culling.** Two-phase occlusion culling against a depth pyramid: last frame's
  visible instances are drawn first, the pyramid is built from their depth, and the rest are tested
  against it and drawn if visible. It replaces the `ObjectDrawer`'s occluder volumes for drawing
  (other readers get their answer as M3.1 decides).
- [ ] **M3.8 Terrain material.** The terrain shading model (decision 3): the colour map, the detail
  layers with their weights, the low-detail texture and the lightmap become native terrain material
  inputs, with each detail layer a standard-surface layer (base colour, normal, roughness) so new
  content can give layers full PBR data. Drawn on the retail patch geometry and CPU culler exactly as
  M2.9 left them; the terrain does not join the GPU scene, since M4 replaces its geometry. The
  material takes only a world position, a normal and the terrain texture coordinates, so M4 can use
  it unchanged. The hemi map is imported where the meshes that read it need it (M3.9).
- [ ] **M3.9 Bundled meshes.** The bundled meshes' load half fills the geometry pool (their index
  buffers too, which stayed D3D9 in M2.6); their materials are imported as in M3.4, with the hemi map
  as an ambient occlusion input where retail reads it; they are registered in the scene with a
  transform per part, as M3.1 found the parts move. Their depth-only queue (`RSMTZOnly`), their
  transparency and the first-person draws go with them. Vehicles and props draw on several maps.
- [ ] **M3.10 Skinned meshes.** The skinned meshes' load half fills the pool; the engine's bone
  matrices are uploaded each frame into a bone buffer, and the meshes are skinned on the GPU
  (in a compute pass into a per-instance vertex range, or in the vertex shader; decided here).
  Their materials are imported, and they are registered in the scene. Soldiers draw, including in
  first person.
- [ ] **M3.11 Close.** On several maps (chosen in M3.1 to cover clouds, the transparent bucket with
  data, trees through the static-mesh arms and compact terrain, which Dalian Plant does not reach):
  the scripted fly-overs validation-clean with synchronization validation, Release frame times
  against M2.11's with the CPU parts listed, a map reload, the menu over the scene, the D3D9 flavour
  still builds, and the summary written.

## Decisions

Owner decisions, 2026-11-27 (also in the README's decisions).

1. **A native material system with a retail import layer.** The renderer's materials are its own:
   PBR metal/roughness, shaded in linear space. Retail content is translated into them when it
   loads, and that translation is the only code that knows retail's technique bits. New content can
   later use the material system directly. Retail's look is not matched.
2. **A persistent GPU scene in M3.** Instances are registered once and culled, LOD-selected and
   drawn from the GPU; the per-frame draw halves of the geometry renderers are replaced, not ported.
   The load halves stay as the import layer. Game state, physics, animation and the engine-facing
   interfaces are not touched; the engine's bone matrices are uploaded, not recomputed.
3. **Terrain shading now, terrain geometry in M4.** M3 gives the terrain its native material on the
   retail patch geometry; M4 replaces the geometry with a GPU-driven heightfield renderer. The
   material is written against position, normal and texture coordinates only, so M4 does not
   change it.
4. **Visibility for readers outside drawing comes from the GPU.** The culling pass writes a
   visibility bit per instance, and the CPU reads last frame's bits without waiting. It is free
   once the pass exists and includes occlusion; a CPU bounds test is kept only for a reader that
   cannot take a frame's delay (decision 2026-11-28).

## Summary

Written when the milestone closes.

## Notes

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
