# M5.13 Retail world out

Status: see the [index](../m5-world.md). After M5.5 to M5.12.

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

## Notes

### 2026-12-01 — done

The overgrowth's and undergrowth's units left in M5.5 and M5.6 and the compiled road's mesh in
M5.7; this task takes out the rest (README: Decals, Particles, Where the code lives):

- **Roads.** `Geom/RoadCompiledRenderer.cpp` and `RoadEditableRenderer.cpp` join
  `BF2_REND_VK_REPLACED`. What both flavours build (the classes, their tables and thunks, reference
  counting, the queues, the seams, the factories) moved unchanged into
  `Geom/RoadCompiledRendererShared.inc` and `RoadEditableRendererShared.inc`, which the retail units
  include in place; `Adapter/RoadRenderers.cpp` includes them with a constructor that binds no effect,
  the listener's per-frame call draining the queue unread (as retail's disabled renderer does),
  `roadCompiledRendererDiscard`, and an editable `drawAll` that logs once (the editor's roads:
  not planned).
- **Decals.** `Geom/DecalSystem/DecalRenderer.cpp` joins the list; `DecalManager` holds the renderer
  by value, so `Adapter/Decals.cpp` defines its constructor and destructor without the effect and
  buffers, and `DecalManager::renderDecals` and `collectDecals` have Vulkan arms that do nothing
  (nothing reaches them).
- **Particles.** The manager's unit stays (settings, console rows, the template registries), but
  retail's instances, pools and the four renderers are not compiled in the Vulkan build: the instance
  `.inl` files, the renderers' construction, draw, release and destruction, and the frame begin and
  end, whose three callers in `BF2Render.cpp` got Vulkan guards. `onPathDraw` logs once if called;
  the templates' two collect callbacks log and stop (only retail's instances call them).
  `psmRuntimeError` moved unchanged from `ParticleManagerRuntime.inl` into the manager's unit, since
  the template registry reports through it; the decals' random stream keeps retail's seed.
- **Skips retagged**: shadow maps, fog (both passes), the glows, the sun flare (both sky passes) and
  post-production to M6; weather and rain "not planned".

**Checks.** The Vulkan client links without the units; the D3D9 flavour (`rend-d3d9-check`) compiles
every touched unit and links `bf2_client`. Sixteen scripts pass, validation 0/0 each (run
`20261201-135440-m513`): the three fly-overs, `reload`, `firefight`, `effects`, `decals`, `roads`,
`trees`, `grass`, `water`, `water-fushe`, `water-karkand`, `impostors`, `spawn` and `soldiers`. No
log has a `[FRONTIER]`, a stop, or a skip line for an M5 system; the skips left are M6's (shadow
maps, per-object point lights and dynamic shadows, fog, glows, the flare, post-production) and the
weather. The fly-overs and the reload differ from their M4.7 baselines by the M5 content (the sea,
trees, the roads' overlay, the lighting since), nothing missing.
