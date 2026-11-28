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

### 2026-11-28 — done

The lighting is in (README, Lighting): `Code/RendVk/Light/` (the environment, exposure, the check),
`Shaders/lighting.slang`, `environment.slang`, `lightcheck.slang`, the debug spheres
(`Scene/Spheres.cpp`, `Shaders/spheres.slang`), and AgX in `Shaders/scene.slang`.

Choices made here, each within the scope:
- **Physical units, pre-exposed.** Sun illuminance in lux, luminance in cd/m2; every lit pass writes
  luminance times the exposure, so the RGBA16F target holds values near 1. Exposure is manual,
  saturation-based EV100 (15, `BF2_REND_VK_EV100`); M6 decides on automatic exposure. A physical
  sky (M6) gives luminance directly.
- **The light block is shared like the material blocks** (`Light/Blocks.h`, `LightFrame`), and the
  row types moved to `Gfx/ShaderShared.h` for both headers.
- **The model:** Lambert and GGX (height-correlated Smith, Schlick), dielectric F0 0.04, roughness
  clamped to 0.045; diffuse ambient from nine SH coefficients, specular from a prefiltered cube
  (128, six levels, roughness linear in the level) with Karis's split sum and Fdez-Aguera's
  multiple-scattering term (the sun's lobe gets the same energy back); Lagarde's specular occlusion
  from the occlusion input; the shadow input scales the sun. Emissive, point lights and the
  lightmap's indirect input come later (M3.5, M6).
- **The capture.** The cube holds the sky's own units; `LightFrame.exposure.z`, the environment's
  intensity, turns one unit into luminance. Whatever draws the sky offers itself each frame with a
  key (`light::offer`); a new key captures at the end of that frame's scene, every mip level drawn
  by the source itself (128 down to 8), so the sky texture's own mipmaps filter the coarse levels,
  then filtered. The dome's key is its geometry, mode, textures and lighting blend: cloud scrolling
  does not capture again, going under water does. Below the dome's horizon the cube is black. The
  graphics layer gained colour attachments by mip level and layer for this.
- **The retail layer's conversion** (`SceneLight.cpp`): the sun is `Lightmanager.sunColor` times
  80,000 lux; the dome's display values become luminance at 0.2 times the sun's illuminance per unit
  (a typical dome then lights a horizontal surface with about a quarter of the sun).
  `BF2_REND_VK_SUN_LUX` and `BF2_REND_VK_SKY_RATIO` override both. M2's retail-shaped shaders (meshes,
  terrain) and the clear colour give display values; their 1 becomes a white diffuser in the sun
  (`FrameConstants.retail`), until M3.5 and M3.10 remove them.
- **AgX** (Sobotka, Wrensch's polynomial fit) replaces the clamp. M6 settles the look.
- **The standard surface's `scene` entries move to M3.5**, which brings the geometry they read; the
  spheres use their own pipeline.

The check (`Light/Check.cpp`, at every start, aborts on a difference): a white furnace (white metal
and white dielectric reflect 1 at roughness 0 to 1 and two angles; five other materials against
the model in C++ with its own DFG integration), a sky over a black ground (the irradiance at five
normals against (1 + cos t) / 2, mirrors facing up, down and 30 degrees above and below the
horizon), the sun alone on seven materials against the BRDF in C++, and the DFG table texel by
texel. The first run caught the prefilter reading every row but the first in the wrong direction,
which the furnace alone could not show; the side mirrors were added for it.

Checked: the check passes; `tools/rendvk/reload.txt` on Dalian Plant with `BF2_REND_VK_SPHERES=1`
captures the environment at each load, draws the spheres lit by the sun and the captured sky, and
quits through the menu with 0 validation errors and 0 warnings. Not looked at: other maps,
under water, and how the M2 shaders' scale sits next to PBR content (M3.5 tunes by eye).
