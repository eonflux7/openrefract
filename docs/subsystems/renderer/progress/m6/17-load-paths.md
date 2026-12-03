# M6.17 Load paths off the draw layer

Status: see the [index](../m6-retail-finish.md). After M6.14.

Today the templates still build D3D9 buffers and effects while they load, though the import reads
only their CPU copies (`m_vertexData` and the like): every map load compiles the retail `.fx` files
(`compileEffectFromFile`), and the client links the effect compiler, vkd3d-shader and MojoShader.

## Scope

Loading a level creates no D3D9 resource and compiles no effect.

- First, find out whether the import reads anything from the effects themselves (technique names,
  combo flags beyond the template's own data); what it reads moves to the template or the import.
- The static, bundled and skinned mesh templates and materials (and their optimizers), the
  particle and mesh-particle templates, `SkyDome`, the light manager's start-up resources (its
  effects and debug meshes; its textures left in M6.16, decision 11), the hemi and environment maps,
  and weather
  (`RainManager`, `LightningManager`; their pass stays logged and skipped) stop creating D3D9 buffers,
  textures and effects in the Vulkan build.
- The debug and editor drawers (`DebugRenderer`, `Debug*Mesh`, `Debug*Graph*`, `DebugLineDrawer`,
  `DebugCircleDrawer`, `EditorSpline`, `SplineControlPoint`, `RoadEditable`) log once and refuse
  (decision 9). The lightmap generation is the editor's and leaves the Vulkan build.
- `RenderView`'s D3DX maths becomes the engine's own.

## Done when

A map load compiles no effect and creates no D3D9 resource; the cold load time is in the notes;
`spawn`, a fly-over and `reload` pass.

## Notes

- 2026-12-03: planned (decision 9).

### 2026-12-03 — census

Run `20261203-101951-m617-census` (`reload` on Dalian Plant, cold cache, the stand-in's census on):

- The cold first load takes 79.3 s, the reload 5.0 s. The cold cost is the effect runtime: the
  cache gains 1,161 compiled effects (296 MB), 1,056 of them bundled-mesh `RaShader` permutations
  and 84 skinned-mesh ones. The bundled and skinned templates register every permutation the
  `.mfx` names (`meshBuildTechniqueMasks`, `Ra::getShader`); only static meshes skip them (M2.7).
  The Vulkan draws read none of them: the bundled draw (`BundledMeshDraw.cpp`) and its quality
  masks are replaced, and the imports read the template's own data (combo flags, texture slots,
  the technique names in the file), never an effect.
- The permutation lists and the quality masks come from compiling the `.mfx` files with the D3DX
  effect compiler (`MetaFx::generate`); static meshes' load reads their quality mask
  (`finalizeMaterials`, which uv sets to keep).
- `compileEffectFromFile` runs 44 times: 14 effects at start-up (the static and bundled mesh state
  managers, the sky dome, rain, lightning, the menu, font, Swiff, name-tag and full-screen-quad
  effects, three debug drawers), the same 14 again at each of the two device resets, and at the
  first map load `skinnedmesh.fx` and `meshparticlemesh.fx`. The 2D halves (M6.15) never draw
  with them, but their callers look up parameters and techniques on the handles.
- D3D9 resources at a map load: `MeshTemplate::buildVertexBuffers` and `buildIndexBuffer` (46 each
  a load), the light manager's start-up buffers (`initializeLightManager`, 2) and its debug meshes
  through D3DX (`buildLightDebugGeometry`, 10). At start-up: the debug drawers' and line graphs'
  buffers, `FSQuadDrawer`'s, `FontPorted`'s, the lightning's three and the buffer manager's dynamic
  buffers.

### 2026-12-03 — the cut (decision 12)

- The import reads nothing from the effects: no technique, parameter or combo flag beyond the
  templates' own data, so the cut is at the draw layer's entry points. `ShaderManager`, `Effect`,
  `DiceEffect`, `FXParameter`, `BufferManager`, `Ra/EffectManager`, `Ra/RaShader` and
  `Ra/RaShaderPermutator` leave the Vulkan build for `Adapter/Effects.cpp`, `Adapter/Buffers.cpp` and
  `Adapter/RaShaders.cpp`; the bodies both flavours keep moved unchanged into
  `ShaderParameterShared.inc`, `ResourceTrackerShared.inc` and `Ra/RaParameterBlocksShared.inc`.
- `staticMeshBuildTechniqueMasks` (`meshBuildTechniqueMasks` for all three mesh kinds) reads no
  `.mfx` in the Vulkan build: four masks with every bit, no permutations. `effectManagerGetMetaFx`
  answers none.
- The light manager's debug meshes, the debug meshes (box, cylinder, polygon, torus, X), the debug
  line drawer's D3DX line and the spline control point's sphere are not made; each logs once
  (`debugDrawingRefused`). Lightmap generation (`Geom/LightmapGeneration/`,
  `StaticMeshLightmapGeneration.cpp`) is not built (`Adapter/Lightmaps.cpp`; the static mesh's
  light-sampler slots stop). `RenderView` builds its inverse and orthographic projection itself.

### 2026-12-03 — check

Run `20261203-104522-m617-check` (cold cache, census on): `reload`, `spawn` and `dragon-flyover`
pass, validation clean.

- The cold first load of Dalian Plant takes 8.4 s (79.3 s before), the reload 4.7 s; the effect
  cache stays empty. Spawn and Dragon Valley load in 4.8 and 5.0 s.
- The stand-in creates two objects in the whole session, both at start-up: `QueryManager`'s
  occlusion and event probes (M6.18). Nothing at a map load: no buffer, declaration, shader or
  texture, and no `compileEffectFromFile`. The census rows left are state setters at start-up, the
  device's teardown and the fog's render state.
- No retail effect begins a pass; the only refusal logged is `DebugLineDrawer`'s at start-up.
- The comparisons score as before the change (reload 13.6/13.6/17.9, Dragon Valley 41.3 at most,
  spawn 72 to 84 against a baseline older than the HUD): the picture is unchanged.
- The D3D9 flavour (`linux-client`) builds.
