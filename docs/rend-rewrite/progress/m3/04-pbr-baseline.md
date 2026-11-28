# M3.4 PBR shading baseline

Status: see the [index](../m3-native-base.md).

## Scope

- The standard surface lit by the sun as a directional light, with diffuse ambient from the sky and
  specular ambient from an environment cube, and with occlusion and shadow inputs.
- The cube is captured from the scene's own sky when the level loads and prefiltered (decision 8).
  The capture takes whatever sky draws, so M6's atmosphere replaces the dome without changing it.
- Specular occlusion from the occlusion input keeps sheltered surfaces from reflecting the open
  sky.
- An exposure and a standard filmic tonemap replace the clamp, so PBR output is viewable; M6
  settles the look.
- The sky moves into the same light units, so it sits with the scene.

## Done when

The shading is checked against a reference (a furnace test and a few known materials), not against
retail.

## Notes
