# M6.8 Fog and the draw range

Status: see the [index](../m6-retail-finish.md). After M6.1.

## Scope

Height fog and the draw range (decision 4, M5 decision 12, settled before this task: README
decisions, 2026-12-01, Fog).

- **The model** (native, `air()` and `airWater()` in `frame.slang`): an exponential height fog with
  a density at a reference height, a start distance, a height falloff and a colour. The optical depth
  is integrated analytically along the ray from the start distance to the surface. The fog colour is
  in the sky's units (to linear, times the environment's intensity and the exposure), plus a small
  forward lobe of the sun's colour (one strength and one sharpness for every level) where the fog is
  thick. Blended and additive draws take it through their premultiplied alpha, as the hook defines.
- **The fit** (retail layer): each level's density and start distance match its 50 % and 90 % depths
  (M6.1's table, retail's `calcFog`) on a horizontal ray at the reference height, the median height
  of the level's ground. Where that needs a start before the camera (Songhua Stalemate, Highway
  Tampa), the start is 0 and the 90 % depth is matched. The scale height is 300 m for every level,
  tuned here. The fit's numbers per level go in the notes.
- **The range's end:** the transmittance is scaled to 0 over the last 15 % of the range, so every
  view ends in full fog colour on the sphere at the view distance. The projection's far plane moves
  to twice the range; the far plane the engine reads is unchanged.
- **The sky** takes the fog in a band above the horizon: full fog colour at the horizon, easing to
  its own colour over about 10 degrees (amended in this task: the height fog over the range washed
  the clouds out); in the environment's capture likewise.
- **Under water:** the water fog fitted the same way (no height falloff) and its colour, blended in
  over the first 10 m below the surface as retail's `postProductionUpdateFog` does; the sky's
  underwater mode unchanged.
- **The water surface** (`airWater`): the fog over the water's own light and the dimming of what is
  seen through it, without fogging the scene behind twice.
- M5.12's crossfade checked under the haze.
- A CPU check that logs each level's fitted transmittance at retail's 50 % and 90 % depths.

## Done when

The fog matches retail's 50 % and 90 % depths at the reference height on the four maps, and the 90 %
depth on Songhua Stalemate and Highway Tampa (the strongest hazes); nothing pops at the range's end
on the ground, from a hilltop or from an aircraft; the sky meets the range's end without a line;
validation-clean.

## Notes

### 2026-12-02 — fog and the range in

**What landed** (README, Fog and the draw range): `Fog/Fog.{h,cpp}` and `Fog/Blocks.h` hold the
native fog (the medium, the fit from two depths, the frame block), `Shaders/fog.slang` its
transmittance, light and the sky's form; `frame.slang`'s `air()` and `airWater()` apply it, the sky's
record carries it with the dome-to-world matrix, and `Adapter/Fog.cpp` converts retail's live
`FogRange` and `FogColor` (already blended to the water fog under water). The world half moves the
projection's far plane to twice the range (`scene::withFarPlane`), and `scene::viewPlanes` puts a
perspective view's far plane at its range when that is nearer.

**The fits** (offline from M6.1's table; the live log lines below agree to the metre). Retail's
depths and the native start and extinction; `*`: the start falls before the viewer, so it is 0 and
the 90 % depth alone is matched (where the native 50 % then falls in brackets).

| Level | 50 % / 90 % (m) | Start (m) | Extinction (/m) |
| ----- | --------------- | --------- | --------------- |
| Dalian Plant | 484 / 589 | 439 | 0.0154 |
| Daqing Oilfields | 320 / 410 | 281 | 0.0179 |
| Dragon Valley | 314 / 414 | 271 | 0.0161 |
| FuShe Pass | 321 / 387 | 292 | 0.0243 |
| Great Wall | 112 / 334 | 17 | 0.0073 |
| Gulf of Oman | 310 / 396 | 273 | 0.0188 |
| Highway Tampa `*` | 46 / 267 (80) | 0 | 0.0086 |
| Mashtuur City | 79 / 144 | 51 | 0.0249 |
| Midnight Sun | 253 / 360 | 206 | 0.0150 |
| Operation Harvest | 229 / 377 | 165 | 0.0109 |
| Operation Road Rage | 213 / 314 | 169 | 0.0158 |
| Operation Smoke Screen | 326 / 457 | 269 | 0.0123 |
| Operation Blue Pearl | 42 / 71 | 29 | 0.0543 |
| Operation Clean Sweep | 278 / 476 | 193 | 0.0081 |
| Road to Jalalabad | 113 / 193 | 79 | 0.0202 |
| Sharqi Peninsula | 133 / 169 | 118 | 0.0458 |
| Songhua Stalemate `*` | 22 / 180 (54) | 0 | 0.0128 |
| Strike at Karkand | 29 / 90 | 2 | 0.0261 |
| Taraba Quarry | 383 / 483 | 340 | 0.0160 |
| Wake Island 2007 | 414 / 528 | 365 | 0.0141 |
| Zatar Wetlands | 257 / 371 | 208 | 0.0141 |

**Runs** (`tools/rendvk/run.py`, 1920x1080, warm cache, 0 validation messages each):

- `fog` (Dalian Plant): the fit's log, native transmittance 0.500 and 0.100 at 484 m and 589 m at the
  reference height 154.6 m; the range's end is soft from the ground, the sea and the hill; from the
  air (450 m and 700 m up) the ground under the view's centre lies beyond the 610 m range and the
  view ends in fog there, as it should; the sky's horizon meets the range's end without a line. From
  just above the sea the whole fog (439 m to the range) falls in about 6 pixels under the horizon, so
  the sea looks unfogged up to a soft line: the wall's start, where retail's cubic has already taken
  a tenth by 300 m.
- `karkand`, `fushe`, `dragon`: 0.500 and 0.100 at retail's depths on each (Karkand 29 / 90 m, start
  2 m; FuShe 321 / 387 m, start 292 m; Dragon Valley 314 / 414 m, start 271 m); the dust, the blue
  distance and the grey read as retail's and the range's end is soft in every held view.
- `fog-level` on Songhua Stalemate: 0.100 at 180 m, 0.753 at 22 m (retail 0.5), as decided.
- `fog-level --map Highway_Tampa` crashes twice in the level load, before the world draws, in the AI
  DLL (`AIStrategicArea::postLoadInit` → `ai::BFGame::getControlPointInfo`, SIGSEGV): outside the
  renderer and not reached by this change. Highway Tampa loaded in M3.13's sweep; the crash is not
  investigated here. Its fit is checked offline only (above).
- The quick suite's first run showed the height fog over the range washing Dalian Plant's clouds
  out to about 20 degrees; the sky now takes the fog in a 10 degree band above the horizon (owner
  decision, README).

**Known differences from retail, left as they are** (owner decision, 2026-12-02): on Strike at
Karkand the fog looks heavier than retail's, for three reasons. The fog colour displays at about 74 %
of retail's (a full-fog pixel 120/100/62 against `Renderer.fogColor` 163/135/86), because it goes
through the sky's conversion (the environment's intensity, the exposure and the tonemap), which maps
retail's display colours darker; fog and sky stay consistent with each other, and the exposure is
M6.10's. Between the matched depths the exponential is denser than retail's plateau (at 60 m 22 % of
a surface's light gets through against retail's 31 %; at 70 m 17 % against 26 %). And the fog goes by
distance, where retail's goes by view depth, so the view's edges are foggier (60 m at the edge of a
60 degree view: 14 % against 22 % at its centre).

**Closed with two checks open** (owner decision, 2026-12-02): Highway Tampa's fit is checked offline
only (its single-player load crashes in the AI DLL, above), and M5.12's crossfade under the haze was
seen only in held views on Songhua Stalemate, not in a flight. After the sky's band, `fog` and the
quick suite pass with 0 validation messages; the Dalian Plant baseline predates the fog.
