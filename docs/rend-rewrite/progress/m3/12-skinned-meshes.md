# M3.12 Skinned meshes

Status: see the [index](../m3-native-base.md).

## Scope

- **Geometry.** The import layer puts the geometry into the pool in a packed layout of the
  renderer's own (two bones per vertex in vanilla).
- **Bones.** The engine's bone matrices (the pointer `setBoneTransforms` stores, final before the
  deferred point) are copied in the adapter's update into a bone buffer.
- **GPU skinning.** The meshes are skinned by a compute pass into a per-instance vertex range, since
  several passes use the skinned vertices (first person, M6's shadows, motion vectors). The
  per-part palette multiply moves there too.
- **Materials:** colour and normal. The object-space normal maps (19 of 34) are converted to
  tangent space at import, and the four shared by two meshes are checked to agree.

## Done when

Soldiers draw, including in first person.

## Notes
