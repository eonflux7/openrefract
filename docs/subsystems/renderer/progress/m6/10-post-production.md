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
  (decision 5). `PostProductionFrameWork.cpp` leaves the Vulkan build here, not in the link task (M6.18).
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

- Built 2026-12-02. The retail object was not rewritten in the adapter: `PostProductionFrameWork.cpp`
  split as the road renderers' did, its state, tables, listener, presets, fog and console accessors
  into `PostProductionFrameWorkShared.inc` (both flavours), the D3D9 effect, helper textures and draw
  left in the `.cpp`. The constructor and the detach reach the effect and the textures through three
  includer hooks at their shipped places. Checked by compiling the D3D9 unit before and after: the
  same functions at the same sizes, only local label numbers and the two moved static tables' owners
  differ. Both flavours build and link.
- The concussion runs inside the tonemap pass, on the light before AgX, rather than in a target of
  its own: the same result without the extra target, and the temporal history is still untouched
  (the tonemap only reads it). The bloom chain is Jimenez's 13-tap down and tent up (Call of Duty:
  Advanced Warfare), not a dual filter.
- The tinnitus record on Dalian Plant is attack 1 s, hold 2 s, release 4 s (not the constructor's
  0.5, 2, 2). The concussion follows it in seconds; re-arms are found through retail's frame count,
  which the Vulkan unit advances as retail's draw did.
- The console's TV switch leaves the tint black (the TV colour is 0 until the TV preset sets white),
  so `postfx` sets `renderer.tvColor 1/1/1`. A TOW was not driven: the feed is reached through the
  same owner state the TV preset sets, and the HUD's distortion values through its defaults and
  `renderer.tvInterference`.
- First feed drafts: the barrel pushed the picture's edges off the screen and the tear shifted almost
  every line; the barrel now keeps the corners and the tear is a narrow band of three-line groups.
- The look, tuned with console rows added for it (`renderer.ev100`, `renderer.bloom`,
  `renderer.look`): five candidates over 17 views of the four maps, then five more. A power above 1.2
  darkened the midtones of Dalian Plant, already the darkest; saturation 1.4 burned Dragon Valley's
  yellows. Settled: EV100 14.5, bloom 0.04, look slope 1, offset 0, power 1.1, saturation 1.15, one
  exposure for every level. Before and after: the `dalian`, `fushe`, `karkand` and `dragon` scripts
  with `BF2_REND_VK_EV100=15 BF2_REND_VK_BLOOM=0 BF2_REND_VK_LOOK=1,0,1,1` (sessions
  `20261202-115526-before`) and without (`20261202-120047-after`): midtones a little brighter, colour
  a little richer, nothing newly clipped. The sun's and sky's conversion was not retuned.
- Timing (`--timing dragon`, RelWithDebInfo, 1080p, RTX 2060): the bloom chain 0.13 ms (first down
  0.06, five downs 0.03, five ups 0.04), the tonemap 0.08 ms.
- `postfx`, the four map scripts and `--suite quick` pass, validation 0/0.
- Follow-up, 2026-12-02: the owner found Daqing Oilfields (not among the four tuned maps) too
  contrasty, its shadows almost black. The cause was the sky light, not the tonemap: it was the
  captured dome times 0.2 of the sun's luminance, so a dark painted dome lit the shadows little,
  whatever the level's own sky colour. Daqing's dome measures 0.115 units straight up against
  Karkand's 0.767, while its sky colour over its sun is 0.48 (Dalian 0.55). The dome's intensity now
  keeps each level's `Lightmanager.skyColor` over `sunColor` (README, the retail layer's
  conversion), with a balance of 0.62 that keeps the four tuned maps' sky light at a geometric mean
  of 1: Daqing x4.1, Dalian x1.14, FuShe x1.57, Karkand x0.98, Dragon Valley x0.57. The fog and the
  flare keep the old scale (`exposure.w`), so they look as tuned; the dome, its reflections and the
  ambient light move together. Checked on Daqing (refinery and old city, shaded and sunlit sides)
  and `dragon` against the old balance (`BF2_REND_VK_SKY_BALANCE` set to the old value): Daqing's
  shadowed sides open up and its sky lightens, the fog unchanged on both; Dragon Valley's sky and
  shadows a little darker. Validation 0/0.
