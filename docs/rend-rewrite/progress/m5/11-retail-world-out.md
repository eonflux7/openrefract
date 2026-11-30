# M5.11 Retail world out

Status: see the [index](../m5-world.md). After M5.3 to M5.10.

## Scope

The retail draw units of the M5 systems leave the Vulkan build, as M4.6 did the terrain's.

- `RendVk.cmake`'s `BF2_REND_VK_REPLACED` takes the overgrowth's, undergrowth's, roads' (compiled
  and editable renderers), decals' and particles' units that the adapters replaced; what other code
  shares of them moves into `.inc` files both flavours include. The world half calls the native
  passes in their places and no longer skips them.
- The world half's remaining skips are retagged to the milestones that own them (fog, glows, the
  flare and post-production: M6; weather: not planned).
- The D3D9 flavour still builds.

## Done when

The Vulkan build links without those units, the M4.7 maps run without a `[FRONTIER]` or a skip
line for an M5 system, and the D3D9 flavour builds.
