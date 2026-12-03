# M6.9 The flare and the glows

Status: see the [index](../m6-retail-finish.md). After M6.8.

## Scope

The sun flare and the glows through one native glare-sprite system, with their visibility found on
the GPU (decision 7, settled before this task: README decisions, 2026-12-02, The flare and the
glows).

- **The sprites** (native): a sprite is a world point or a direction at infinity, with a texture,
  a size (metres, or an angle at infinity), an emissive colour, a test radius, an optional fade by
  its angle from the view's axis and a fade time. The CPU hands over changes only.
- **The visibility pass:** one compute dispatch at the start of the frame, on the last frame's
  opaque and water depth. Per sprite 32
  samples of the depth in a disc of the test radius around its projected centre; a sample is visible
  where the depth lies beyond the centre pulled one test radius towards the camera (at infinity:
  where it sees sky). Off-screen samples are left out; none on screen is 0. The visibility, kept in
  a persistent buffer, moves towards that share with the sprite's time constant (about 0.1 s). No
  readback, no occlusion query.
- **The draw:** one instanced additive draw after the transparent bucket, billboarded in the vertex
  shader, no depth test, scaled by the visibility and the angle fade, through the air hook as an
  additive (alpha 0); a sprite at infinity takes the sky's horizon band. It writes the
  anti-aliasing mask as the additive particles do.
- **The flare** (retail layer): `flaresprite` with the level's flare texture, placed as retail's
  `SkyDome::drawFlare` places it (`Skydome.flareDirection`, else the sky light's), its angular size
  from the sprite mesh at retail's 100 m, retail's view-angle fade (cos θ − 0.9, times 10) and
  `flareFadeAdd`/`flareFadeMul`, in the sky's units; hidden under water.
- **The glows** (retail layer): each bundled mesh's `alpha_one` part becomes a sprite at part 0's
  position: its texture, the quad's size, a test radius of a twentieth of its half side, as bright as the
  unlit additive particles (`retailLux / π` per unit); shown and hidden with its mesh through the
  bundled sync. A part that is not one quad is logged and sized from its bounds.
- The SkyDome flare skips (passes 1 and 2), the additive queue's skip and the import's "glows not
  drawn yet" log retired.
- A `flare` script on Dalian Plant: a pan past the sun behind a building and the terrain, and the
  glows seen in the open and through a wall.

## Done when

The flare fades behind buildings and terrain, Dalian Plant's and Midnight Sun's glows draw and hide
behind walls, validation-clean.

## Notes

- Built 2026-12-02. The visibility reads the last frame's depth (`scene::previousDepth`) from
  `scene::begin`, a frame late, which the 0.1 s smoothing hides. A sample's surface distance comes
  from the depth and the projection's own terms (`p14 / (d - p10)`); comparing clip depths directly
  hid every glow.
- Dalian Plant's 33 glows (`glow3`, `glowshit`) are the rooms' ceiling lights, centred under the
  ceilings inside the buildings, not the lamps on the outside walls (checked by putting the camera
  at two glows' centres). Retail's ray against the collision meshes let them shine through the
  walls; the depth hides them behind any drawn wall, which is the intended behaviour. They show
  through doors and windows and in the open (plant-15, town-30).
- The glows' test radius is a twentieth of the half side (0.1 m for `glow3`), not the flare's fifth:
  at 0.42 m the test, pulled that far towards the camera, came out through the thin wall of the
  glows-town-behind building and its ceiling light leaked at about a tenth (3 of 32 samples).
- The flare in the sky's units only tints the sky near the sun, where retail's display-space add
  clipped it to white. Its look is left to the tonemap and exposure (M6.10), not to a gain here.
- Midnight Sun: 92 glows (`glow2_xp2`, `glow3_xp2`, `glow_red_xp2`) import and draw (the `flare`
  script with `--map Midnight_Sun`); its views are Dalian's, so hiding there is not shown by a view.
- `flare` passes on Dalian Plant, validation 0/0.
