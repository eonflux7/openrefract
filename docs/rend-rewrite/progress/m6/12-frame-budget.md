# M6.12 Frame budget

Status: see the [index](../m6-retail-finish.md). After M6.3 to M6.11.

## Scope

100 fps at 1920x1080 on the RTX 2060 (decision 6): a Release frame of at most 10 ms at the 95th
percentile on the four maps' fly-overs and the firefight, with every M6 system on at high quality.

- Measure, find the largest parts (the ground's draw first, M5.14), optimise until the target holds;
  occlusion culling moves here from M7 if the measurements need it (PLAN.md).

## Done when

The target holds on every run; the notes give each system's GPU and CPU parts.

## Notes
