# M6.4 Motion vectors and anti-aliasing

Status: see the [index](../m6-retail-finish.md). After M6.2.

## Scope

Three anti-aliasing settings: off, SMAA and temporal (decision 1).

- **Motion vectors.** A velocity target written by every opaque pass: the GPU scene from each
  instance's and joint's previous transform and the wind's last frame (the scatter's instances
  included), the ground and terrain from the camera, the first-person overlay from its own previous
  view; the camera's previous view-projection in the frame constants.
- **Temporal.** A sub-pixel jitter on the scene's and the overlay's projections (not on shadow views),
  a history in linear HDR before the tonemap, reprojected by the motion vectors and clamped to the
  current neighbourhood; a mask for the blended draws and the water, which have no motion vectors; a
  texture mip bias while it is on; a reset on a camera cut and a resize.
- **SMAA.** The reference's edge detection, blend weights and neighbourhood blending on the
  tonemapped image, its area and search textures vendored with their licence.
- The setting as a renderer console row; the video options map onto it in M6.11.

## Done when

Each setting works on the four maps' fly-overs and in the firefight, with captures of edges,
foliage and the dithered fades, and the cost of each at 1080p in the notes; validation-clean.

## Notes
