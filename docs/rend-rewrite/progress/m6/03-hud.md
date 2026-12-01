# M6.3 HUD and name tags

Status: see the [index](../m6-retail-finish.md). After M6.2.

## Scope

The in-game HUD and the name tags draw (M6.1: the only paths still drawing through the stand-in).

- `QuadDrawer::flush` records its quads through `Draw2D`, as the menu's 2D halves do, with its two
  `QuadWithTexture` passes' states and parameters; the HUD's textures (loaded maps, the fonts drawn
  to textures, the minimap) found through the bridge or `texture::of`.
- `NameTagRenderer`'s names, icons, armour bars and vehicle icons the same way, with the fog the name
  tags read.
- `session.txt`'s captures show the spawn screen, the HUD, the map, the scoreboard, the squad screen
  and the commo rose; `play-spawned.txt` can be played by hand.

## Done when

Every HUD screen the session reaches draws, the stand-in's draw census shows no skipped draw in a
session, and the run is validation-clean.

## Notes
