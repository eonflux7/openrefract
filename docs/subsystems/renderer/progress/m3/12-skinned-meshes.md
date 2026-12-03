# M3.12 Skinned meshes

Status: see the [index](../m3-native-base.md).

## Scope

- **Geometry.** The import layer puts the geometry into the pool in a packed layout of the
  renderer's own (two bones per vertex in vanilla).
- **Bones.** The engine's bone matrices (the pointer `setBoneTransforms` stores, final before the
  deferred point) are copied in the adapter's update into a bone buffer. The skinned mesh's own
  touch, called by the adapter's deferred pass in place of the D3D9 draw half, makes the
  translations M3.7's scope lists for it: geom and LOD to variant, and the FOV override to first
  person (M3.7 notes).
- **GPU skinning.** The meshes are skinned in the scene's vertex shader, through the jointed path
  M3.11 added: the engine's bones become the instance's joints, and the retail layer turns each
  lod's per-material palettes into one joint list (amended 2026-11-29, below). The per-part palette
  multiply moves into the touch's joint matrices.
- **Materials:** colour and normal. The object-space normal maps (19 of 34) are converted to
  tangent space at import, and the four shared by two meshes are checked to agree.

## Done when

Soldiers draw, including in first person.

## Notes

### 2026-11-29 — vertex-shader skinning, not a compute pass

The scope asked for a compute pass that skins into a per-instance vertex range, so that several
passes (first person, M6's shadows, motion vectors) reuse the skinned vertices. Owner decision: the
vertex shader instead. The renderer targets mid-budget PCs, so ray tracing, the strongest reason for
pre-skinned vertices, is not planned. Vanilla blends two bones with one weight, which costs a few
instructions per vertex in each pass, while a compute pass writes the vertices out and reads them
back in every pass, twice over for motion vectors, which costs bandwidth that mid-range GPUs have
least of. The scene already keeps each joint's previous transform for motion vectors. If M6's shadow
cascades show the repeated skinning in a profile, a compute pre-pass can be added then without
changing the scene's interface.

### 2026-11-29 — soldiers draw

Skinned meshes draw from the GPU scene (README, Skinned meshes): `Import/SkinnedMesh.{h,cpp}`,
`Import/ObjectNormals.{h,cpp}`, `Mesh/SkinnedMeshBuffers.inc`, `Mesh/SkinnedMeshDraw.inc` and
`Mesh/SkinnedMeshScene.cpp`. The scene needed no change: M3.11's jointed path already blends weighted
joints.

What the content holds (24 skinned files, read with `mesh_materials.py`'s reader):
- **One layout.** Every file is a 52-byte float vertex: position, normal, one blend weight, the blend
  indices (`D3DCOLOR`: two palette indices, the bitangent's flip in byte 2, as `RaShaderSM.fx` reads
  it), one texture coordinate set and a tangent. Every file is a triangle list.
- **Palettes.** A lod has up to four palettes, one per material, which `updateBonePalettes` fills
  from the lod's part records and the engine's bones each frame; a vertex indexes its material's
  palette. The soldiers' lods have up to 63 entries in all, the kits 16, the flags 24.
- **Normal maps.** The soldiers' and the parachute's maps are object-space (`_b_os`, 13 distinct
  files; the census's "19 of 34" counted material slots); the kits', flags', cloth line's, oil pump's
  and antenna's are tangent-space `_b`. The `_b_os` maps are DXT1, DXT3, DXT5 or A8R8G8B8.
- **Texture names change at load.** A deferred texture load renames the texture to its cache key, the
  path lowercased without `.dds` (`TextureManager::reupload`, `texture::attach`, as retail's
  `Texture.cpp` does), so a test for the `_b_os.dds` suffix fails once images arrive. The import
  reads the names once, when the parts are recorded, and accepts both forms. The bundled import's
  name tests (`glass`, `specularlut` and the like) are substrings and still match.

Choices made here, each within the scope:
- **Palettes as one joint list per lod.** The touch builds the joints of the lod the instance draws
  (lod 0 unless the engine chose one), with retail's palette product, as affine transforms; the
  identity without a skeleton, zero for the excluded part.
- **World bounds from the joints**, each joint's bind-pose box over the vertices it moves placed by
  its matrix, so a prone or crouching soldier is enclosed.
- **Object-space maps converted on the CPU, off the frame.** The top level is read back, the rest
  runs on a worker thread (36 to 250 ms a map); until then a soldier has no normal map. Run in the
  frame, the Chinese and US maps' conversions took about 1.2 s together in the first frame that
  drew soldiers.
- **Mirrors per triangle.** Comparing each map with the vertex normals at the vertices showed that
  most materials fit directly (mean cosine 0.93 to 0.98), but mirrored copies share texels: one 1p
  arm across x, gear on the 3p bodies across y (82 triangles fitting at 0.95), some across z. Each
  triangle takes the single-axis mirror that fits its vertex normals by a margin better than none.
  One 1p arm material (1,384 triangles on the Chinese and US bodies) fits no mirror well (0.4 to
  0.8): its bind pose does not match the map, so retail lights it wrongly too, and so does this.
- **Shared maps.** Four maps serve two meshes each (1p bodies and a head per faction pair). The second
  mesh's conversion, compared over the texels it covers with the one in use: mean 5 to 7 degrees,
  52 to 73 % of texels within 5 degrees. The two meshes' vertex normals differ over the same texels,
  so their conversions differ by that much; the first mesh's is used.
- **Alpha-tested techniques** (`alpha_test` in the technique name, read in `readMaterials`) cut at
  127/255 and draw both faces, as retail's `finalizeMaterials` sets them for its alpha materials.
  No source in this tree writes the material's `isAlpha`, `hasNormalMap` or `objSpaceNormalMap`
  bytes outside the constructor and copies (searched by name, not checked in the binaries), so the
  D3D9 flavour's alpha test and normal maps for skinned meshes may never switch on; not followed up
  here, since the D3D9 draw is the reference only.
- **Not used:** gloss (the normal map's alpha), the SpecularLUT, `humanskin`, the light easing and
  gather (M6), the `SkinnedMeshRenderer` submissions.

Checked, on Dalian Plant in single player, 16 players with bots:
- `tools/rendvk/spawn.txt`: the first-person arms and gloves draw with the rifle and the pistol, bent
  by the arm bones; quits with 0 validation errors and 0 warnings.
- `tools/rendvk/soldiers.txt` (new): spawns as `spawn.txt` does, then two full turns of captures. A
  teammate bot draws in third person mid-stride with its kit, and the first-person idle animation
  moves the fingers. 13 skinned templates imported, 117 standard material instances, none failed;
  13 maps converted. 0 validation errors and 0 warnings over 5,908 presents; the level unload
  leaves the scene with 0 instances.
- `tools/rendvk/reload.txt`: loads, disconnects, loads again and quits through the menu with 0
  validation errors and 0 warnings over 6,010 presents; both unloads leave the scene with 0 instances
  (388 meshes stay with their templates, the 13 skinned ones among them).
- The D3D9 flavour builds (`bf2_client`, `BF2_REND_VK` off).

Not checked: a normal-map conversion still running when its template is released (the reload
script's views show no soldier, so nothing was converted there; the job keeps its own copies and its
result is dropped), the other maps' soldiers (the MEC and EU textures were converted only as far as
Dalian Plant loads them: the Chinese and US ones here), a prone or crouching soldier's bounds, a
lod the engine sets explicitly, a soldier with an excluded part, the flags and parachutes in view,
and the MSVC gates (not available on this machine). Frame times are M3.13's.
