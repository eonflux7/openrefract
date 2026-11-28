# M3.3 Material system

Status: see the [index](../m3-native-base.md).

## Scope

The native material system (decision 1, the layering rule).

- **Shading models** with typed parameter blocks: the standard surface and terrain.
  - The standard surface takes base colour, normal, roughness and metalness, occlusion, an optional
    detail map (colour and normal on a texture coordinate set and tiling of its own) and an alpha
    mode (opaque, cutout or blended).
  - Terrain is a general layered model (M3.10).
  - Foliage, water, particles and decals come with their content in M5.
- **Material instances are persistent:** created when content loads, kept in a GPU material buffer
  with bindless textures, freed when the content unloads, never rebuilt per frame.
- **Parameter layouts** are written once and shared by C++ and Slang (generated, or checked by
  reflection when the pack is built), not kept in sync by hand.
- **Pipelines:** one per shading model and pipeline state (blend, cull, depth), made when a level
  loads.
- Everything is shaded in linear space.
- Shading modules the retail layer owns (M3.5) are models of their own with their own blocks; no
  native model knows them.
- Whether new content gets a material file format of its own is noted here and decided later; the
  instance structure must not depend on retail's.

## Done when

A README section, `Code/RendVk/Material/` and the shader modules are in.

## Notes
