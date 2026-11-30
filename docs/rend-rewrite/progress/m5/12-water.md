# M5.12 Water

Status: see the [index](../m5-world.md). After M5.1.

## Scope

Water as a native surface (decision 8).

- **The surface.** A water material in the material system, through the air hook (M5.2): scrolling or flowing normal maps,
  Fresnel reflection of the captured sky cube (M6 adds screen-space reflections over it), refraction
  of the opaque scene and absorption by the depth of water seen through it, shore fade and foam from
  the water's depth over the heightfield. It needs a copy of the opaque scene's colour, made once a
  frame before the transparent draws, only when water is visible, at half resolution unless that
  shows; the depth is read in place, bound read-only while the water tests against it. The water's
  height is published for emitters held to the surface (M5.10).
- **Bodies.** Any mesh can carry the surface; an optional infinite plane at a height draws the open
  sea out to the view's far plane.
- **The import.** The water statics' materials become the water surface, with the terrain object's
  water settings (colours, scroll, speed, normal map, specular) converted to its parameters; the
  level's sea-water level gives the sea plane where M5.1 finds the content wants one.
- Underwater (the camera below the surface) is recorded as it looks, not handled, unless M5.1 finds
  the game goes there often.

## Done when

On the M4.7 maps (and a map with open sea if none of them has it) the water draws with reflection,
refraction and shore, validation-clean, with its GPU time recorded.
