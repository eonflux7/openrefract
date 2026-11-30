// rend-rewrite M5.2: the GPU scene's test producer of a transient stream (GpuScene/GpuScene.cpp,
// testStream; BF2_REND_VK_TEST_STREAM). [TEMP] Writes a square grid of instances of one mesh
// around a point, each turning about the vertical axis, and a count that steps down and back every
// 30 frames, so the stream's culling, levels, bins, motion and count are all exercised. Native
// (README, Rules).
import streamrecord;

[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

struct TestPush
{
    uint instanceBuffer;  // GpuScene.h, StreamTarget
    uint firstRow;
    uint capacity;
    uint countBuffer;
    uint countOffset;
    uint mesh;
    uint variant;
    uint frame;
    float4 origin;  // xyz: the grid's centre; w: the spacing
    float4 cull;    // GpuScene.h, Cull
};
[[vk::push_constant]] ConstantBuffer<TestPush> push;

void turned(float angle, float3 at, out float4 t[3])
{
    const float c = cos(angle), s = sin(angle);
    t[0] = float4(c, 0.0, s, at.x);
    t[1] = float4(0.0, 1.0, 0.0, at.y);
    t[2] = float4(-s, 0.0, c, at.z);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csMain(uint3 id: SV_DispatchThreadID)
{
    const uint count = push.capacity - ((push.frame / 30) % 4) * (push.capacity / 8);
    if (id.x == 0)
        g_rw[push.countBuffer].Store(push.countOffset, count);
    if (id.x >= count)
        return;
    const uint side = uint(ceil(sqrt(float(push.capacity))));
    const float half = 0.5 * float(side - 1);
    const float3 at = push.origin.xyz + float3(float(id.x % side) - half, 0.0, float(id.x / side) - half) * push.origin.w;
    float4 now[3], before[3];
    turned(float(push.frame) * 0.02 + float(id.x) * 0.37, at, now);
    turned(float(push.frame - 1) * 0.02 + float(id.x) * 0.37, at, before);
    storeStreamInstance(g_rw[push.instanceBuffer], push.firstRow + id.x,
                        streamInstance(push.mesh, push.variant, now, before, push.cull));
}
