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

### 2026-11-28 — done

The system is in (README, Material system): `Code/RendVk/Material/` (registry, instances, material
buffer, pipelines, the standard surface, the start-up check) and `Shaders/material.slang`,
`standard.slang` and `materialcheck.slang`. Nothing draws through it yet; M3.4 adds the standard
surface's `scene` entries and M3.5 fills it. (Amended by M3.4: the `scene` entries come with
M3.5's geometry.)

Choices made here, each within the scope:
- **Layouts are shared by a header, not generated or reflected.** `Material/Blocks.h` is valid C++
  and Slang: rows of `float4`, `uint4` and `int4` only, so no layout rule can differ, and a
  `public` macro for Slang. Lighter than a generator, and the start-up check proves the agreement on
  the GPU at every start.
- **Models and passes are registered at run time** rather than listed in an enum, so a model the
  retail layer owns (M3.5's dirt and crack module) registers itself without the native code naming
  it. Blocks have a fixed size per model; terrain (M3.10) picks a fixed number of layers or a
  second block.
- **One material buffer** for every model, addressed in 16-byte rows, with a CPU copy. Freed rows
  are reused by blocks of the same size; uploads wait for the frames in flight (the layer's upload
  barrier), so no deferred reuse is needed. Device re-creation refills it from the copy.
- **Pipelines for every model, pass and state are made at prepare** (six per model and pass: three
  alpha modes, one- or two-sided), not per level: the set is small and fixed, and nothing is made at
  first draw. A model registered later gets its pipelines when its entry is added.
- **Absent textures are index 0** (the table's placeholder) and take neutral values, so the block
  needs no feature bits.
- **sRGB through views.** The graphics layer gives every sampled 8-bit RGBA and BC1 to BC3 texture
  that is not a target an sRGB view (mutable format with a two-format list); Swiff, fonts and the
  2D halves keep reading the plain view. The swizzle check covers it. Formats with no sRGB form are
  refused as colour by the standard surface; M3.5 converts them (its scope now says so).
- **The standard surface's conventions:** the ORM channel order (occlusion, roughness, metalness)
  and a roughness range instead of a factor (the range with 0 as its low end is a factor);
  metalness 0 by default; a detail colour that multiplies in linear space with a factor (retail's
  gamma-space multiply is the same product, since the transfer curve is close to a power, so a
  factor of 1 keeps it; a factor above 1 gives a detail map that brightens as well); detail does not
  touch alpha; detail normals reoriented onto the base normal (reoriented normal mapping); normal
  maps with +y along increasing v; premultiplied blending; front faces clockwise and triangle lists
  only (M3.5 converts strips).
- **The derivative frame is normalised per axis.** The first run of the check failed on it: the
  cotangent frame kept the tangents' relative lengths (Schüler's form), so a normal map bent
  differently there than with a vertex tangent. Both frames now give unit axes.

Not decided here, for later:
- New content's material file format. `standard::Desc` is what one would fill; nothing in the
  instance depends on retail's structures.
- Blocks hold bindless indices. A texture that is replaced while an instance names it (a reload)
  leaves the instance on the old index until its owner calls `standard::update`; M3.5 checks whether
  the texture manager replaces textures in place.
- Emissive is not an input yet; it comes with the content that needs it (M6's glow), as a new row.

Checked: the client starts, the swizzle check reads the sRGB view back, the material check passes
(`[rend-vk] material: check: 4 standard-surface cases evaluate on the GPU as expected`), and
`tools/rendvk/reload.txt` on Dalian Plant loads, reloads and quits through the menu with 0
validation errors and 0 warnings; the world draws as before.
