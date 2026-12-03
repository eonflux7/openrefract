# M6.19 Close

Status: see the [index](../m6-retail-finish.md). After every other M6 task.

## Scope

On the four maps, with bots and vehicles: the fly-overs, the walks and the firefight;
validation-clean with synchronization validation; the frame budget (M6.11); a map reload leaving
nothing behind; the D3D9 flavour still builds. (The session and the rejoin left with M6.13.)

## Done when

All of the above pass and the milestone summary is written.

## Notes

### 2026-12-03 — done

Runs: single player (`--singleplayer-map`, 16 players with bots), 1920x1080, RTX 2060, warm pipeline
cache, through `tools/rendvk/run.py`, on the code of M6.18 with the two changes below. The four
fly-overs cover the walks (each has its slope, road and ground walks; Dragon Valley a tree walk),
and `firefight` (Dalian Plant) the bots, their vehicles, decals, particles and the muzzle flashes'
lights. Every run below ended with exit 0 and without a `[FRONTIER]` or a stop.

**Synchronization validation** (RelWithDebInfo, `BF2_REND_VK_VALIDATION=sync`). The first run
(`20261203-120740-m619-sync`) found one error in four of the six runs, the same one each time:
`vkCmdCopyBuffer` WRITE_AFTER_WRITE on the glare records. The glare system (M6.9) uploads its
changed records in `update` and again in `draw`; a record changed in between was copied twice in the
same upload batch, and `Device::upload` put no barrier between buffer copies, so the two copies could
land in either order. Upload batches now keep the byte ranges each buffer was written in since their
last copy-to-copy barrier, and a copy overlapping one of them gets a transfer barrier first
(`Device::Impl::orderBufferWrite`): uploads to the same bytes land in call order, and copies to
disjoint bytes still need no barrier. The four runs again on the fix (`20261203-121519-m619-sync2`),
FuShe Pass and Karkand from the first:

| Run                     | Presents | Validation |
| ----------------------- | -------- | ---------- |
| Dalian Plant fly-over   | 13,523   | 0 / 0      |
| FuShe Pass fly-over     | 10,534   | 0 / 0      |
| Karkand fly-over        | 10,651   | 0 / 0      |
| Dragon Valley fly-over  | 9,079    | 0 / 0      |
| `firefight` (Dalian)    | 17,647   | 0 / 0      |
| `reload` (Dalian)       | 14,527   | 0 / 0      |

**The frame budget** (decision 6), Release (`out/build/rend-vk-release`, validation off),
`--timing --suite timing`, SMAA T2x, sun shadows and lights high, from the spawn screen on
(`frametimes.py --skip loading,loaded,menu,quit`; run `20261203-122029-m619-timing`). Interval
p50 / p95 / p99, ms, against M6.11's close:

| Run                        | Frames | M6.11 p50 / p95 | Interval              | GPU                  |
| -------------------------- | ------ | --------------- | --------------------- | -------------------- |
| Dalian Plant fly-over      | 8,353  | 5.44 / 7.20     | 4.98 / 6.48 / 6.87    | 4.93 / 6.32 / 6.52   |
| FuShe Pass fly-over        | 5,147  | 6.54 / 8.12     | 5.89 / 8.03 / 9.37    | 5.82 / 7.53 / 8.48   |
| Strike at Karkand fly-over | 5,234  | 5.30 / 6.48     | 4.79 / 6.66 / 8.18    | 4.74 / 5.83 / 6.37   |
| Dragon Valley fly-over     | 3,807  | 6.47 / 8.45     | 6.02 / 8.54 / 9.91    | 5.90 / 7.66 / 8.73   |
| Firefight, Dalian Plant    | 30,306 | 7.06 / 8.28     | 6.60 / 8.66 / 10.22   | 6.43 / 7.84 / 8.51   |

The target (10 ms at p95) holds on every run, with 1.3 to 3.5 ms to spare. Three frames went over
16.7 ms (the firefight's 21.9 and 20.0 ms, FuShe Pass's 20.2 ms), all CPU frames (16.1 to 18.5 ms of
CPU against 5.5 to 8.2 ms of GPU), as in M5.14.

**The map reload** (`reload`, and every run's unload at quit): the GPU scene empties (752 instances
on Dalian Plant, 2,515 on Dragon Valley, to 0), with the scatter's layers and stream, the trees'
instances and the particles (0 emitters, instances and ring slots left), as at M5.14; the meshes stay
with their templates (370 at both unloads on Dalian Plant). The menu draws over the scene before and
after the reload. At device destruction the geometry pool still holds 2 ranges (under 0.1 MB) in
every run since M6.14 at least, at the same count after one load or two, so they do not grow with the loads. They were the
impostors' shared quad (its vertices and indices, M5.12): `impostor::release`, which the screen
calls before it destroys the device, dropped the atlases and the depth target but not the quad, though
its header said so. It frees it now (`quad()` makes it again on the next device); a `reload` after
the fix ends with no range left (run `pool-leak`, validation 0/0).

**The fog queues.** The world half still logged `RSMTFogPass` and `RSMTFogTransparentPass` as "not
drawn yet (M6)". No drawer of the Vulkan build fills them (M6.1's census) and the fog they drew is the
surfaces' (M6.8), so the two skip calls are replaced by a comment, as M6.9 did for the additive
queue. Weather stays logged and skipped (not planned).

**The D3D9 flavour** (`out/build/linux-client`) builds `bf2_client` on this code; the Vulkan
RelWithDebInfo and Release builds too. The Windows MSVC gates were not run (no MSVC on this machine);
both changes are under `Code/RendVk/`, which only the Vulkan build compiles.
