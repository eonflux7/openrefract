# M3.11 Bundled meshes

Status: see the [index](../m3-native-base.md).

## Scope

- **Geometry.** The import layer puts the template's geometry into the pool in a packed layout of
  the renderer's own, not through retail's buffer build. Vanilla uses one vertex declaration for 500
  of its 506 bundled files (M3.2).
- **Materials:**
  - colour → base colour;
  - roughness and metalness from the surface-class table, with the gloss in the colour map's alpha
    (the `colormapgloss` techniques) varying roughness within the class's range (decision 11);
  - the normal map;
  - the GI map (133 materials; retail multiplies diffuse and specular by it) → occlusion. Whether
    the maps are coloured is checked here;
  - the alpha modes → cutout and blended;
  - animated UVs (6 materials) → a per-instance UV transform;
  - the SpecularLUT is dropped, and the env-mapped techniques need no translation (M3.4's specular
    ambient).
- **Instances** come through the adapter with a transform per part (M3.7). The bundled mesh's own
  touch, called by the adapter's deferred pass in place of the D3D9 draw half, makes the
  translations M3.7's scope lists: geom and LOD to variant, first person (the FOV override, and the
  local player's vehicle in first-person view without the top-down camera), the flags, the excluded
  part as a hidden part, and part 0's matrix in every part when part 1 holds the zero-matrix marker
  (M3.7 notes).
- **Passes.** The depth-only queue (`RSMTZOnly`), transparency and the first-person draws go with
  them. First person uses the renderer's second view (`+0xD4`) and draws after the world. Before the
  depth-only queue is mapped, find what content reaches it; if it masks surfaces (water inside
  hulls, for example) it becomes a native depth-mask material.
- **Ambient from the hemi map.** The terrain's hemi map becomes a general ambient input for these
  meshes: sky visibility and ground colour over the terrain, read at the instance's position, so a
  vehicle under a building or in a valley is not lit by the open sky before M6 has shadows and
  ambient occlusion. M6 decides whether its lighting replaces it.
- Meshes drawn as particles (`MeshParticleMesh`, most of `effects/`) are M5.

## Done when

Vehicles and props draw on several maps.

## Notes
