# M5.3 Trees

Status: see the [index](../m5-world.md). After M5.2.

## Scope

The vanilla trees, drawn where the level places them (decisions 1 and 2).

- **Persistent instances** in the GPU scene: an instance registered once that stays live without a
  touch each frame, culled and drawn on the GPU like any other. General: any static content may use
  it. Its removal is explicit, at its owner's end.
- **The overgrowth adapter.** The Vulkan flavour replaces the overgrowth's translation units with an
  adapter object, as M4.6 did the terrain's: the class the engine creates and its console rows stay,
  with retail's semantics where they mean something native (the view distance becomes the trees'
  fade distance); its load reads what the trees need and nothing else. At load it adopts each
  object with `getIsOvergrowth` as retail does (the geometry component cleared, so the engine
  adapter's walk does not touch it) and registers its geometry as a persistent instance with the
  object's transform. `OvergrowthShadowmap.raw` becomes each instance's sun visibility
  (`setVisibility`). Instances leave with the level.
- **The import.** The static import translates the trees' vegetation techniques (leaf and trunk) into
  the foliage surface and the standard surface, with the wind weights M5.2 sets.
- The adapter's occlusion queries are answered as M5.1 finds they must be.

## Done when

On the M4.7 maps every tree object draws at its placement with its collision (checked by walking
into trees and by a script comparing instance transforms with the objects'), validation-clean, with
the trees' GPU time and the scene's instance counts recorded, and a reload leaving no tree instance
behind.
