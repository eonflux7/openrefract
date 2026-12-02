# M6.5 Shadow views

Status: see the [index](../m6-retail-finish.md). After M6.1.

## Scope

The scene draws into views other than the camera's (M4 decision 7, M5 decision 10).

- The GPU scene's culling over a list of views, each with its own frustum, cull size and level
  choice; a depth-only pass per view with the cut-out surfaces tested; the casters flag
  (`castsShadow`) honoured.
- The scatter generates for the cells within range of every view (M5 decision 14).
- The ground drawn into a view (its quadtree selected for that view).
- A debug view of a shadow view's depth.

## Done when

A test view from the sun draws the scene's depth with every kind of instance and the ground, at
its cost noted, validation-clean.

## Notes

### 2026-12-01 — done

**What landed** (README, Depth views): `Scene/DepthViews.{h,cpp}` holds the frame's depth views (a
`scene::View` and a D32F target each, at most 8, set by their owner every frame) and draws one
depth pass per view before the scene pass opens. The GPU scene's culling pass runs for each view
after the camera's (`gpuscene::DepthView`, `drawDepth`), the ground's quadtree is selected and drawn
for each (`ground::update`'s depth views, `drawDepth`), and every mesh model gives an entry for the
new material pass `scene::kDepthViewPass`: standard, foliage and static layers with their cut-out
prepass stages (dither, alpha test), the impostor surface with a depth entry of its own (`psDepth`;
an orthographic view's quad faces along its direction). Water has no entry and is not drawn there,
nor are blended parts; `castsShadow` is honoured (`castersOnly`).

**The choice made here:** a view's frustum is its own, but the range, the fade by size and the level
of detail stay the camera's, in the GPU scene and the ground alike, with a per-view scale on the
cull size and the level threshold. An instance then has the same form in every view (what casts is
what is seen, no self-shadowing between two levels of one tree), and a view adds only what its
frustum holds. The scatter needed no change: it already generates around the camera in every
direction (M5 decision 14).

**Checks.** `BF2_REND_VK_DEPTH_TEST=<metres>[:down]` adds a test view (orthographic, along the sun
or straight down, around the camera, 2048²); `BF2_REND_VK_DEPTH_DEBUG=<view>[:<zoom>]` draws a
view's depth as an inset. `tools/rendvk/depth-views.txt` (along the sun, 100 m) holds Dalian Plant's
crane, the powerplant's vehicles, the grass and the tree stand; `depth-views-levels.txt` holds the
same looking down with every chain's coarse levels near the camera (`BF2_REND_VK_LEVEL_PIXELS`).
Runs `20261201-195530-depth-views+depth-views-levels` and earlier, RelWithDebInfo with validation:
validation 0/0 in every run, no `has no depth view entry` line. The insets show the statics, the
ground (its slopes facing the sun, and the hills that put Construction Site and the west tree stand
in shadow from Dalian's 22° sun), the trees' cut-out crowns, the grass as alpha-tested specks,
coarse levels and impostor crowns in the levels run, and from above the powerplant's Type 98 and
jeep. From the sun those two stand on the silos' shadow side and are hidden, as they should be.

Not shown: a soldier in a view at a size that can be told apart. The spawn's clicks miss now and
then (the HUD pointer's relative moves; not chased, owner's call), so the scripts do not depend on
it: `depth-views-levels` spawns first and fails the run when the spawn misses (it did once, in run
`20261201-195530`); `depth-views` does not spawn. Jointed meshes go through the same culling and the
same `meshVertex` as in the camera's view.

**Cost at 1080p**, Release, RTX 2060, `--timing depth-views` (run `20261201-195650-depth-views`, the
held views, 700 frames): the test view's pass (2048², 100 m) 0.38 ms at the median, 0.60 at p95,
1.00 at most; its culling 0.02 + 0.01 ms (`cull depth view`, `... stream`), its ground selection
0.01 ms; the inset 0.03 ms. The whole frame's GPU time 4.8 to 5.6 ms at the median across the
views. Depth pipelines are drawn in the camera's bin order, so a view switches pipeline more often
than it needs; M6.11 sorts them if the cascades show it.

For M6.6: the gfx layer has no depth bias and a depth attachment binds layer 0 only, so cascades in
one array texture need `DepthAttachment` to take a layer, or one texture per cascade.
