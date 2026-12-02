# M6.11 Frame budget

Status: see the [index](../m6-retail-finish.md). After M6.3 to M6.10.

## Scope

100 fps at 1920x1080 on the RTX 2060 (decision 6): a Release frame of at most 10 ms at the 95th
percentile on the four maps' fly-overs and the firefight, with every M6 system on at high quality.

- Measure, find the largest parts (the ground's draw first, M5.14), optimise until the target holds;
  occlusion culling moves here from M7 if the measurements need it (PLAN.md).

## Done when

The target holds on every run; the notes give each system's GPU and CPU parts.

## Notes

### Frame constants in a uniform buffer (found during M6.7's cost check, 2026-12-02)

Every shader loads `FrameConstants` whole from a bindless storage buffer (`frame.slang`,
`loadFrame`: `g_buffers[buffer].Load<FrameConstants>(offset)`). On the RTX 2060 the lit surface
shaders sit at 230 to 254 registers per thread (`BF2_REND_VK_PIPELINE_STATS=1` logs every pipeline's
counts from VK_KHR_pipeline_executable_properties), and 164 to 168 even without M6.7's light walk;
occupancy is low and the scene pass pays for it. A suspected part of it: values loaded from a storage
buffer early and used late (the sun's cascades, the local lights' cell matrix, the froxel grid) are
held in registers across the whole surface evaluation, where a uniform buffer's would be read from
the constant bank as operands. Experiments during M6.7 showed the register count jumping by about
90 with small changes to how the light cell is found (a fixed cell: 168; the real one: 254), which
points at an allocator threshold rather than one heavy piece of code.

To do: read the frame constants from a uniform buffer (a bindless uniform-buffer array or one
per-frame binding in the pipeline layout), every shader that takes them moved together; measure
the registers and the scene pass before and after. It complements M6.7's lit and unlit pipeline
variants (geometry no listed light reaches draws without the light walk): it lowers both. If the
gap between the two variants shrinks to little afterwards, measure whether the unlit variants
still pay for their extra pipelines and bins.

### 2026-12-02 — the baseline

Release (`out/build/rend-vk-release`), 1920x1080, RTX 2060, SMAA T2x, sun shadows and lights high
(their defaults), `--timing --suite timing` (the four fly-overs and the firefight), from the spawn
screen on (`frametimes.py --skip loading,loaded,menu,quit`), ms p50 / p95 (run
`20261202-155004-m611-baseline`):

| Run | Interval | CPU | GPU | Ground draw | Scene | Far cascade |
| --- | -------- | --- | --- | ----------- | ----- | ----------- |
| Dalian Plant fly-over | 8.70 / 12.93 | 3.53 / 5.51 | 8.65 / 12.67 | 4.33 / 6.04 | 5.61 / 8.83 | 0.50 / 0.78 |
| FuShe Pass fly-over | 11.05 / 14.36 | 3.79 / 6.20 | 10.96 / 13.77 | 4.86 / 6.82 | 7.13 / 9.51 | 0.71 / 1.05 |
| Strike at Karkand fly-over | 9.09 / 12.11 | 3.54 / 5.58 | 8.98 / 11.45 | 3.68 / 5.05 | 5.69 / 7.64 | 0.41 / 0.50 |
| Dragon Valley fly-over | 9.20 / 12.33 | 3.74 / 5.43 | 9.03 / 12.03 | 4.14 / 5.30 | 5.42 / 7.95 | 0.57 / 0.92 |
| Firefight, Dalian Plant | 12.15 / 14.22 | 5.24 / 6.88 | 11.87 / 13.44 | 6.27 / 7.17 | 8.33 / 9.74 | 0.59 / 0.74 |

Every run is GPU-bound; the scene pass (the ground's draw inside it) is most of the frame.

### 2026-12-02 — the frame constants from uniform buffers

Done as the note above proposed. The bindless table gains binding 8, uniform buffers over the
transient blocks: each block's first 4 MiB gets one descriptor per 256 bytes, written once when the
block is made (16 blocks' worth reserved), so an allocation aligned to 256 bytes has a uniform-buffer
index of its own (`TransientAllocation::uniform`) and nothing is written per frame. `frame.slang`
declares `g_frames` there as `ConstantBuffer<FrameConstants, ScalarDataLayout>` (the storage
buffers' layout, so the C++ block is unchanged; the device now requires `scalarBlockLayout` and
`descriptorBindingUniformBufferUpdateAfterBind`). `scene::FrameRef::buffer` is the uniform index;
the shaders and push blocks are otherwise unchanged.

Registers (`BF2_REND_VK_PIPELINE_STATS=1`, run `ubo-stats` against `pcss-stats-tables`), fragment
stage: every lit surface 252–255 → 127–128 (standard, retail static layers, foliage, impostors,
blended, the ground); their unlit variants 166–168 → 96 (foliage 125, the ground 163); the water
168 → 127–128; the glare 50 → 23. Vertex stages change by a few. The `shadows` captures match the
baseline but for the foliage moving in the wind; validation 0/0.

Same runs as the baseline (run `20261202-160257-m611-ubo`):

| Run | Interval | CPU | GPU | Ground draw | Scene | Far cascade |
| --- | -------- | --- | --- | ----------- | ----- | ----------- |
| Dalian Plant fly-over | 6.61 / 9.87 | 2.16 / 4.39 | 6.55 / 9.37 | 2.96 / 4.05 | 3.86 / 5.76 | 0.45 / 0.72 |
| FuShe Pass fly-over | 7.89 / 10.78 | 3.19 / 5.20 | 7.87 / 10.28 | 3.15 / 4.06 | 4.41 / 6.00 | 0.65 / 0.91 |
| Strike at Karkand fly-over | 6.67 / 8.36 | 2.48 / 3.80 | 6.53 / 8.04 | 2.37 / 3.24 | 3.63 / 4.79 | 0.41 / 0.55 |
| Dragon Valley fly-over | 7.46 / 9.86 | 3.04 / 4.66 | 7.30 / 9.60 | 2.74 / 3.43 | 3.90 / 5.47 | 0.60 / 0.86 |
| Firefight, Dalian Plant | 9.35 / 11.31 | 3.87 / 5.61 | 9.10 / 10.62 | 4.59 / 4.71 | 5.88 / 6.77 | 0.59 / 0.73 |

The scene pass fell by a third, the ground's draw by 30 %. FuShe Pass and the firefight are still over
10 ms at p95. Next: the ground's unlit variant kept 163 registers; its terrain surface and layers are
still loaded whole from the material's storage buffer (`terrainsurface.slang`).

### 2026-12-02 — the ground: its surfaces, one pipeline, drawn after the meshes

- **Surfaces from a uniform buffer.** Each frame the ground copies its regions' terrain blocks (at
  most 16, 1056 bytes each, from the material system's CPU copy, `material::block`) into one
  transient uniform buffer; `terrainsurface.slang` reads a block through `ITerrainBlock` (the
  material buffer for the check, the copy for the draw). The lit ground shader stays at 128
  registers, the unlit one went 163 → 150; ground draw 0.3–0.5 ms faster on every run (run
  `20261202-161629-m611-ground`).
- **One pipeline.** The unlit variant now had more registers than the lit one: drawing every node
  lit saved another 0.7–0.9 ms (FuShe Pass p95 9.83 → 8.74 ms, the firefight 10.02 → 9.18; run
  `m611-litonly`). `psGroundUnlit` is gone; both halves of the lists draw in one call. The
  selection still splits the lists by light; nothing needs the split now.
- **The ground after the opaque bucket** (`Scene/BF2RenderWorld.inc`): the ground's pixels cost the
  most, and drawn first it was shaded under every building, tree and plant. Budget views (below),
  GPU p50 per map before → after: Dalian Plant 8.18 → 6.92 ms, FuShe Pass 8.37 → 7.54, Strike at
  Karkand 7.21 → 5.83, Dragon Valley 8.74 → 8.36; a road view's ground draw 2.61 → 0.11 ms (runs
  `b-lit`, `b-last`). `flyover` and `shadows` with validation and `BF2_REND_VK_GROUND_CHECK=1`:
  0/0, the check clean; the shadows captures match; the flyover's baseline predates M6.8's fog,
  and its differences are the fog's.

**Budget views** (`tools/rendvk/budget-*.txt`, `--timing --suite budget`, owner's request): four
held views per map (300 frames each) and one turn, at the poses where the fly-overs' GPU time was
highest (from run `m611-ubo`, poses rebuilt from the scripts), and on Dalian Plant four views over
the fight after spawning. About 2 min 50 s for the suite against 8.5 min for `--suite timing`;
for comparing builds while tuning. The fly-overs and the firefight stay the done check.

Left: a full `--suite timing` run on this state to check the target; the far cascade and the
water as the next parts if it is not met.
