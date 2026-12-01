# M6.10 Post-production and exposure

Status: see the [index](../m6-retail-finish.md). After M6.4, M6.6 to M6.8.

## Scope

The TV view and the shell-shock blur natively (decision 5), and the manual exposure and the tonemap
tuned once the sun's shadows, the lights and the fog are in.

- A post pass after the anti-aliasing and before the tonemap where it acts on light, after it where it
  acts on the picture: the TV (noise, gradient, distortion, interference, colour) from the TV
  preset's parameters, and the tinnitus blur from its envelope.
- Retail's post-production frame (`postProductionPrepare`, `postProductionFinish`, `FSQuadDrawer`)
  no longer runs; the expansion's night vision, flashbang and gas mask are logged and refused.
- Checked with a TV-guided missile (TOW) and an explosion near the player.
- The exposure (EV100, per level if the levels need it) and the tonemap's curve tuned on the four
  maps against retail's look; the sun's and sky's conversion retuned with them if needed, which the
  lights follow (decision 3). The exposure stays manual (auto exposure is M7).

## Done when

The TV view and the shell shock show in a run that reaches them, no post-production draw reaches
the stand-in; the exposure and tonemap settled and recorded with before and after captures of the
four maps; validation-clean.

## Notes
