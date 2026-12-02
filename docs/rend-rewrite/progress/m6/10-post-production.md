# M6.10 Post-production and exposure

Status: see the [index](../m6-retail-finish.md). After M6.4, M6.6 to M6.8.

## Scope

Two native screen effects, a bloom, and the tonemap and exposure settled (decision 8, settled before
this task: README decisions, 2026-12-02, Post-production and exposure). Retail's look is not matched:
the effects keep only what drives them, and the tonemap aims at a look that holds on every level.

- **The retail layer** (`Adapter/PostProduction`): replaces retail's post-production object in the
  Vulkan build. It registers the `PostProductionFrameWork` singleton with the calls the engine makes
  (the vehicle HUD's interference, roll, frequency and scale; the TV console values; the fog and
  water fog state `Adapter/Fog` reads, and `GameLogic`'s fog), listens for `ECGameLogic` 13 (the
  tinnitus: attack, hold, release) and drives the native effects. Retail's frame
  (`postProductionPrepare`, `postProductionFinish`, `FSQuadDrawer`, the TV's and tinnitus' textures)
  no longer runs; the expansion's night vision, flashbang and gas mask are logged and refused
  (decision 5). `PostProductionFrameWork.cpp` leaves the Vulkan build here, not in M6.14.
- **The bloom chain** (native): the resolved scene downsampled and upsampled at half resolution and
  below (a dual-filter chain), energy-conserving, mixed in at a few percent before the tonemap, so
  the sun, the flare, the glows, muzzle flashes and explosions read as bright. Its levels are shared
  with the concussion.
- **Concussion** (native, the shell shock): a strength 0..1 the retail layer drives from the
  tinnitus envelope. On the light, after the temporal resolve and before the tonemap, into its own
  target (the history stays clean): the bloom chain's levels mixed in more towards the screen's
  edges, a slight double image, colour drained and a darkening vignette. One frame only: no frame
  history.
- **Camera feed** (native, the TV view): a strength and noise, dropout, roll, band frequency and band
  scale, a tint, from the retail layer. On the picture, after the tonemap and the anti-aliasing,
  before the HUD: when on, the anti-aliasing writes an intermediate target and the feed writes the
  swapchain; when off it costs nothing. Monochrome with a contrast curve and the tint, grain made in
  the shader (no noise textures), faint scanlines, a rolling horizontal tear, a slight barrel and
  vignette, dropout lines by interference.
- **The tonemap**: AgX with its look (slope, offset, power, saturation) as a native grading block,
  tuned for a good look across the four maps, not for retail parity. **The exposure**: one global
  EV100, retuned if the look needs it; a per-level value only if a level comes out wrong, recorded
  with its reason. The sun's and sky's conversion retuned only if needed, which the lights follow
  (decision 3). The exposure stays manual (auto exposure is M7).
- A `postfx` script: a TV-guided missile (TOW) and an explosion near the player; captures of the four
  maps before and after the tonemap.

## Done when

The camera feed and the concussion show in a run that reaches them; the bloom on the flare, glows and
muzzle flashes; no post-production draw reaches the stand-in and `PostProductionFrameWork.cpp` is out
of the Vulkan build; the look and exposure recorded with before and after captures of the four maps;
within the frame budget's share (the chain under 0.5 ms at 1080p on the RTX 2060); validation-clean.

## Notes
