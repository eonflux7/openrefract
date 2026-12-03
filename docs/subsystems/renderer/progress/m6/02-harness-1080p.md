# M6.2 Harness at 1080p

Status: see the [index](../m6-retail-finish.md). After M6.1.

## Scope

The test harness at 1920x1080 (decision 6).

- `tools/rendvk/run.py` runs the client at 1920x1080; the window size stays an option for other
  runs.
- Every script's positions converted: the menu's 800x600 positions into the 1440x1080 menu area
  centred in the window, the HUD's (`hud-click`) into the 16:9 HUD layout (`docs/widescreen-hud.md`);
  the comments that give the old formulas updated.
- The frame-timing runs (`--timing`, `frametimes.py`) at 1080p, and a timing baseline of today's
  frame on the four maps (Dalian Plant, FuShe Pass, Strike at Karkand, Dragon Valley) that the later
  tasks and M6.11 measure against, with a fly-over for Dragon Valley (`dragon-flyover.txt`) like the
  others'.
- New capture baselines for every script.

## Done when

Every script in `tools/rendvk/` passes at 1080p with its captures showing what its comments
say, the baselines are saved, and the notes give the four maps' Release frame times at 1080p.

## Notes

### 2026-12-01 — done

**The window.** `run.py` runs the client at 1920x1080 (`--width`, `--height` change it). The menu's
800x600 positions now sit in a 1440x1080 area centred in the window (x = 240 + 1.8 mx, y = 1.8 my,
from x = 107 + 1.3325 mx, y = 1.333 my), and the HUD is 1066.7x600 logical units at 16:9, the
spawn screen's centred panel moved right by 53.3 units. Both were checked with the D3D9 flavour,
which draws the HUD (run `20261201-152523-m62-calib`): JOIN GAME, the in-game menu's QUIT and YES,
the HUD pointer over Special Forces and over Construction Site at the predicted places (1.8 screen
pixels per HUD unit, so the pointer's 1.2 HUD pixels per count still holds). DONE was hit at its left
edge, so its position is 855 rather than 843. Every `click`, `move`, `hud-click` and `pointer` in
`tools/rendvk/*.txt` was converted, and the comments that gave the old window and formulas updated;
mouse-look turns (`move-rel`) do not depend on the window.

**The heavy map is Dragon Valley.** Kubra Dam (decision 6's first choice) cannot be hosted as single
player: its archive has AI strategic areas only for conquest 32, so the AI's assertion "There are no
strategic areas defined" stops the load (`AIMain.cpp`). Mashtuur City, Blue Pearl and Wake Island lack
them too. Dragon Valley is the densest level (1,703 statics, 1,548 trees), with a 500 m view, 16 lamps
on the ship in its river and the sun at 43°. `dragon-flyover.txt` (new) flies an overview, the
village, the ship's lamps, a view into the sun, a long shallow view at the draw range, a walk
through the densest trees and a turn among statics.

**Runs** (RelWithDebInfo, 1920x1080, `--baseline`): all 26 scripts besides `play-spawned` (which hands over to a player and never quits) pass,
validation 0/0, and their baselines are saved (runs `20261201-152854-m62-1080p`,
`20261201-160755-m62-rerun`, `20261201-161023-m62-dragon`). `water-particles` failed once on a quit
event from the window during the load (`BF2::handleInGameWinMessages`), not reproduced on the rerun.
Captures checked: every menu page of `menu-walk`, the spawn and turns of `soldiers`, both loads of
`reload`, the Dragon Valley views.

**Frame times at 1080p**, Release (`out/build/rend-vk-release`, validation off, `game.lockFps 0`, no
captures), RTX 2060, from `spawn-screen` on (`frametimes.py --skip loading,loaded,menu,quit`; run
`20261201-161211-m62-timing`), in ms, p50 / p95 / p99 / max:

| Map, path | Frames | Interval | CPU | GPU | GPU `ground draw` | CPU `world` |
| --------- | ------ | -------- | --- | --- | ----------------- | ----------- |
| Dalian Plant fly-over | 8,353 | 3.73 / 5.01 / 5.51 / 9.02 | 1.47 / 2.42 / 3.15 / 8.33 | 3.63 / 4.88 / 5.25 / 6.38 | 2.21 / 2.94 / 3.24 / 3.61 | 0.71 / 1.13 / 1.56 / 2.92 |
| FuShe Pass fly-over | 5,147 | 4.14 / 5.03 / 5.83 / 7.32 | 1.63 / 2.59 / 3.38 / 4.91 | 4.09 / 4.76 / 5.07 / 5.67 | 2.21 / 2.77 / 2.94 / 3.28 | 0.81 / 1.24 / 2.28 / 3.25 |
| Strike at Karkand fly-over | 5,234 | 3.22 / 4.02 / 4.71 / 7.79 | 1.41 / 2.23 / 2.75 / 6.75 | 3.09 / 3.76 / 4.27 / 5.10 | 1.44 / 2.06 / 2.47 / 2.52 | 0.71 / 1.07 / 1.59 / 3.33 |
| Dragon Valley fly-over | 3,807 | 3.63 / 4.70 / 5.63 / 9.56 | 1.45 / 2.49 / 3.23 / 6.61 | 3.46 / 4.26 / 4.56 / 5.17 | 2.00 / 2.46 / 2.52 / 2.83 | 0.74 / 1.35 / 2.42 / 5.74 |
| Firefight, Dalian Plant | 34,963 | 5.57 / 6.67 / 10.37 / 15.62 | 2.32 / 4.52 / 10.33 / 15.57 | 5.44 / 5.73 / 5.85 / 7.55 | 3.42 / 3.52 / 3.67 / 4.41 | 1.24 / 1.63 / 2.25 / 5.69 |

Against M5.14 at 1280x800 the GPU's median grew 1.5 to 1.6 times for 2.0 times the pixels (Dalian
Plant 2.24 to 3.63 ms, the firefight 3.48 to 5.44 ms); the ground's draw is still the largest part
(2.0 to 3.4 ms). Against decision 6's 10 ms at the 95th percentile, today's frame takes 4.0 to 6.7
ms, so M6's shadows, lights, fog, anti-aliasing, HUD and post-production have about 3.3 ms in the
firefight. The firefight's 99th percentile (10.4 ms) and its worst frames (13 to 16 ms) are CPU
frames outside the renderer, whose `world` part stays under 2.3 ms at p99; M6.11 looks at them.
