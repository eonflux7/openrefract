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
