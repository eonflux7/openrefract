# M3.10 Terrain material

Status: see the [index](../m3-native-base.md).

## Scope

The native terrain shading model (decision 3).

- A general layered model: each layer a standard surface (base colour, normal, roughness) blended by
  weight maps, with a far colour and occlusion and shadow inputs.
- It takes only a world position, a normal and the terrain texture coordinates, so M4 uses it
  unchanged, and new content can give layers full PBR data.
- The import layer maps retail's terrain onto it: the colour map, the detail layers and their
  weights, the low-detail texture and the lightmap.
- Drawn on the retail patch geometry and CPU culler exactly as M2.9 left them. They stay in the
  retail layer until M4 replaces them; the terrain does not join the GPU scene.
- The hemi map is imported where the meshes that read it need it (M3.11).
- Compact terrain is not ported unless vanilla content uses it (decision 12): the load logs the
  compact flag, and if no vanilla level sets it, that arm logs and stops.

## Done when

The terrain draws with the native material on the M3.13 maps, and the load logs the compact flag.

## Notes
