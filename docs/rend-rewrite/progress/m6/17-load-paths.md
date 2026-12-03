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
