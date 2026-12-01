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
