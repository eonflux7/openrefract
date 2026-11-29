// rend-rewrite M3.9: the GPU scene's culling pass (GpuScene/GpuScene.cpp, cull).
//
// One thread per instance of the frame's live list. It tests the instance's variant box, placed in
// the world, against the view's six planes; picks the coarsest level of detail whose error projects
// below the pixel threshold (or the variant's own parts); and appends one indexed indirect draw per
// part to its bin, the run of draws that share a pipeline and an index buffer. A bin's draw count
// is the first word of its run in the count buffer; draws past a bin's capacity are dropped and
// counted. The records it reads must match GpuScene.cpp. Native (README, Rules).

// The bindless table's buffer binding (bindless.slang), declared writable: this pass writes the
// draws, the draw records and the counts.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

struct CullPush
{
    uint constantsBuffer;  // CullConstants, from byte constantsOffset
    uint constantsOffset;
    uint liveBuffer;       // the live list: instance indices, from byte liveOffset
    uint liveOffset;
    uint liveCount;
    uint binBuffer;        // per bin: its first draw and its capacity, from byte binOffset
    uint binOffset;
    uint meshBuffer;       // the scene's tables
    uint partBuffer;
    uint instanceBuffer;
    uint variantBuffer;
    uint levelBuffer;
    uint commandBuffer;    // the draws (20 bytes each), the draw records (8 bytes each), the counts
    uint drawBuffer;
    uint countBuffer;
    uint statsOffset;      // byte offset of the statistics in the count buffer
};
[[vk::push_constant]] ConstantBuffer<CullPush> push;

struct CullConstants
{
    float4 planes[6];  // world space; a point p is inside where dot(p, xyz) + w >= 0 for all six
    float4 camera;     // xyz: the camera's position; w: the near plane's distance
    float4 lod;        // x: pixels per unit of error at distance 1; y: 1 for a perspective view;
                       // z: the largest projected error drawn
};

struct VariantRecord
{
    uint firstPart;  // rows of the part table
    uint partCount;
    uint firstLevel;  // rows of the level table
    uint levelCount;
    float4 boundsMin;
    float4 boundsMax;
};

struct LevelRecord
{
    uint firstPart;
    uint partCount;
    float error;
    uint pad;
};

static const uint kInstanceBytes = 208;
// The instance's world bounds (GpuScene.cpp, InstanceRecord), w of the first 1 when they are set.
static const uint kInstanceBoundsOffset = 176;
static const uint kMeshBytes = 256;
static const uint kPartBytes = 32;
static const uint kNoBin = 0xFFFFFFFF;

// The statistics, as words from statsOffset.
static const uint kStatVisible = 0;
static const uint kStatDraws = 4;
static const uint kStatLevelDraws = 8;
static const uint kStatTriangles = 12;
static const uint kStatDropped = 16;

void add(uint buffer, uint address, uint value)
{
    uint ignored;
    g_rw[buffer].InterlockedAdd(address, value, ignored);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csMain(uint3 id: SV_DispatchThreadID)
{
    if (id.x >= push.liveCount)
        return;
    const uint instance = g_rw[push.liveBuffer].Load(push.liveOffset + id.x * 4);
    const CullConstants c = g_rw[push.constantsBuffer].Load<CullConstants>(push.constantsOffset);

    const uint at = instance * kInstanceBytes;
    float4 column[3];
    column[0] = asfloat(g_rw[push.instanceBuffer].Load4(at));
    column[1] = asfloat(g_rw[push.instanceBuffer].Load4(at + 16));
    column[2] = asfloat(g_rw[push.instanceBuffer].Load4(at + 32));
    const uint2 meshVariant = g_rw[push.instanceBuffer].Load2(at + 96);
    const uint4 meshHeader = g_rw[push.meshBuffer].Load4(meshVariant.x * kMeshBytes);  // y: first variant; z: index base
    const VariantRecord v = g_rw[push.variantBuffer].Load<VariantRecord>((meshHeader.y + meshVariant.y) * 48);

    // The box in the world: the instance's world bounds when it has them, else the variant's box
    // with its centre placed and its half extents through the absolute matrix (a box around the
    // placed box).
    const float4 worldMin = asfloat(g_rw[push.instanceBuffer].Load4(at + kInstanceBoundsOffset));
    const float4 worldMax = asfloat(g_rw[push.instanceBuffer].Load4(at + kInstanceBoundsOffset + 16));
    float3 world, reach;
    if (worldMin.w != 0.0)
    {
        world = 0.5 * (worldMin.xyz + worldMax.xyz);
        reach = 0.5 * (worldMax.xyz - worldMin.xyz);
    }
    else
    {
        const float3 centre = 0.5 * (v.boundsMin.xyz + v.boundsMax.xyz);
        const float3 extent = 0.5 * (v.boundsMax.xyz - v.boundsMin.xyz);
        const float4 local = float4(centre, 1.0);
        world = float3(dot(local, column[0]), dot(local, column[1]), dot(local, column[2]));
        reach = float3(dot(abs(column[0].xyz), extent), dot(abs(column[1].xyz), extent), dot(abs(column[2].xyz), extent));
    }
    for (uint i = 0; i < 6; ++i)
    {
        const float4 plane = c.planes[i];
        if (dot(plane.xyz, world) + plane.w + dot(abs(plane.xyz), reach) < 0.0)
            return;
    }
    add(push.countBuffer, push.statsOffset + kStatVisible, 1);

    // The level: the scale is the longest of the transform's axes, the distance that of the
    // bounding sphere's nearest point (the near plane at least).
    uint firstPart = v.firstPart;
    uint partCount = v.partCount;
    bool level = false;
    if (v.levelCount > 0 && c.lod.x > 0.0)
    {
        const float3 axis0 = float3(column[0].x, column[1].x, column[2].x);
        const float3 axis1 = float3(column[0].y, column[1].y, column[2].y);
        const float3 axis2 = float3(column[0].z, column[1].z, column[2].z);
        const float scale = max(length(axis0), max(length(axis1), length(axis2)));
        float distance = 1.0;
        if (c.lod.y > 0.0)
            distance = max(length(world - c.camera.xyz) - length(reach), c.camera.w);
        const float pixelsPerError = c.lod.x * scale / distance;
        for (uint l = 0; l < v.levelCount; ++l)
        {
            const LevelRecord r = g_rw[push.levelBuffer].Load<LevelRecord>((v.firstLevel + l) * 16);
            if (r.error * pixelsPerError > c.lod.z)
                break;
            firstPart = r.firstPart;
            partCount = r.partCount;
            level = true;
        }
    }

    uint draws = 0;
    uint triangles = 0;
    uint dropped = 0;
    for (uint p = firstPart; p < firstPart + partCount; ++p)
    {
        // From byte 8 of the part record: first index, index count, vertex offset, bin.
        const uint4 part = g_rw[push.partBuffer].Load4(p * kPartBytes + 8);
        const uint bin = part.w;
        if (bin == kNoBin || part.y == 0)
            continue;
        const uint2 range = g_rw[push.binBuffer].Load2(push.binOffset + bin * 8);  // first draw, capacity
        uint slot;
        g_rw[push.countBuffer].InterlockedAdd(bin * 4, 1, slot);
        if (slot >= range.y)
        {
            ++dropped;
            continue;
        }
        const uint draw = range.x + slot;
        const uint cmd = draw * 20;
        g_rw[push.commandBuffer].Store4(cmd, uint4(part.y, 1, meshHeader.z + part.x, part.z));
        g_rw[push.commandBuffer].Store(cmd + 16, draw);
        g_rw[push.drawBuffer].Store2(draw * 8, uint2(instance, p));
        ++draws;
        triangles += part.y / 3;
    }
    if (draws > 0)
    {
        add(push.countBuffer, push.statsOffset + kStatDraws, draws);
        add(push.countBuffer, push.statsOffset + kStatTriangles, triangles);
        if (level)
            add(push.countBuffer, push.statsOffset + kStatLevelDraws, draws);
    }
    if (dropped > 0)
        add(push.countBuffer, push.statsOffset + kStatDropped, dropped);
}
