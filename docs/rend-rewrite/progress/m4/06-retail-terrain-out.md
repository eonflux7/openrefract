# M4.6 Retail terrain out

Status: see the [index](../m4-terrain.md). After M4.5.

## Scope

- Retail's patch and ring geometry, its LOD tables, its CPU culler, the terrain walk and
  `Shaders/terrain.slang`'s patch path leave the Vulkan build (`Code/RendVk/Terrain/`, the Vulkan
  halves listed in the README's Terrain section).
- The engine adapter keeps the calls the engine makes on the terrain object that M4.1 listed, with
  their answers now from the cluster or the native terrain (the camera's height above the terrain
  among them).
- The terrain object's sun, GI and water settings stay in the adapter only for the retail readers
  that remain (roads, undergrowth and water until M5); the native lighting already takes its sun from
  the light manager (`Scene/SceneLight.cpp`), not the terrain.
- The engine's terrain quality (`m_lowQualityB`) maps onto the native quality settings (decision 10)
  in place of emptying the import's layer masks. At low quality retail skips the layer tables at load,
  so the import has no masks then: the notes say how it fills the weights in that case.
- The retail import keeps only what loads the maps the stitching needs.
- The README's Terrain section and its code map describe the new terrain.
- The D3D9 flavour still builds with its own terrain.

## Done when

The Vulkan build links without the retail terrain's draw and cull code, the M3.13 maps draw as in
M4.5, and the D3D9 flavour builds.

## Notes
