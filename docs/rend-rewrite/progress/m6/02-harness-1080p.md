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
  frame on the four maps (Dalian Plant, FuShe Pass, Strike at Karkand, Kubra Dam) that the later tasks
  and M6.12 measure against, with a fly-over for Kubra Dam (`kubra-flyover.txt`) like the others'.
- New capture baselines for every script.

## Done when

Every script in `tools/rendvk/` passes at 1080p with its captures showing what its comments
say, the baselines are saved, and the notes give the four maps' Release frame times at 1080p.

## Notes
