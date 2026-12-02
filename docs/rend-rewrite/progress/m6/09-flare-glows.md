# M6.9 The flare and the glows

Status: see the [index](../m6-retail-finish.md). After M6.8.

## Scope

The sun flare and the glows through one native glare-sprite system, with their visibility found on
the GPU (decision 7, settled before this task: README decisions, 2026-12-02, The flare and the
glows).

- **The sprites** (native): a sprite is a world point or a direction at infinity, with a texture,
  a size (metres, or an angle at infinity), an emissive colour, a test radius, an optional fade by
  its angle from the view's axis and a fade time. The CPU hands over changes only.
- **The visibility pass:** one compute dispatch after the opaque and water depth. Per sprite 32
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
  position: its texture, the quad's size, a test radius of a tenth of that size, as bright as the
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
