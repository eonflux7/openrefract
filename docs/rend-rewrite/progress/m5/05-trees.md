# M5.5 Trees

Status: see the [index](../m5-world.md). After M5.3 and M5.4.

## Scope

The vanilla trees, drawn where the level places them (decisions 1 and 2).

- **The overgrowth adapter.** The Vulkan flavour replaces the overgrowth's translation units with an
  adapter object, as M4.6 did the terrain's: the class the engine creates and its console rows stay,
  with retail's semantics where they mean something native (the view distance becomes the trees'
  fade distance); its load reads what the trees need and nothing else. At load it adopts each
  object with `getIsOvergrowth` as retail does (the geometry component cleared, so the engine
  adapter's walk does not touch it) and registers its geometry once as a scene instance with the
  object's transform, the view distance converted into the instance's cull size from its radius
  (decision 11, M5.2). `OvergrowthShadowmap.raw`
  becomes each instance's visibility (`setVisibility`: sun f², sky f, sampled once at load), as M5.1
  found it worth keeping; M6 decides whether its cascades replace it near the camera. Nothing
  is handed to the scene per frame. Instances leave with the level.
- **The import.** The static import translates the trees' vegetation techniques (leaf and trunk) into
  the foliage surface and the standard surface, with the wind weights M5.4 sets.
- The adapter's occlusion queries (+0x38, +0x3C): M5.1 found nothing calls +0x38 outside the drawer
  and only the retail undergrowth render calls +0x3C, so they go with the retail render.

## Done when

On the M4.7 maps every tree object draws at its placement with its collision (checked by walking
into trees and by a script comparing instance transforms with the objects'), validation-clean, with
the trees' GPU time and the scene's instance counts recorded, and a reload leaving no tree instance
behind.
