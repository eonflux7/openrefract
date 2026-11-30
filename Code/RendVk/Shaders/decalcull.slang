// rend-rewrite M5.8: the decals' pass (Decal/Decal.h, update): places, fades and culls the live decals
// and writes the frame's items, in the order the CPU keeps them (oldest first), with their bounds
// for the froxel grid's binning (froxelbin.slang).
//
// One workgroup walks the order list in chunks of 1024: each thread places one decal in the world
// (its box through its owner instance's transform, or its joint's, or as it is for a world decal),
// fades it by its age and its distance, tests its box against the view's planes, and the group's
// prefix sum of the kept ones gives each its slot, so the items keep the list's order. Native
// (README, Rules).
import bindless;
import frame;
import froxel;

// The bindless table's buffer binding (bindless.slang), declared writable: the items, their bounds
// and their count are written through it.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Decal.cpp, CullPush.
struct CullPush
{
    uint frameBuffer;   // the camera's frame constants (frame.slang)
    uint frameOffset;
    uint constants;     // the view's six planes (CullConstants), from byte constantsOffset
    uint constantsOffset;
    uint records;       // DecalRecord per slot
    uint order;         // the live slots, oldest first
    uint orderCount;
    uint instances;     // the GPU scene's instance table and data rows (gpuscene::tables)
    uint data;
    uint instanceRows;
    uint items;         // out: DecalItem per kept decal
    uint bounds;        // out: FroxelBounds per kept decal
    uint countBuffer;   // out: the kept decals, a word at countOffset (zeroed by the caller)
    uint countOffset;
    float time;         // the decals' clock
    uint pad;
};
[[vk::push_constant]] ConstantBuffer<CullPush> push;

struct CullConstants
{
    float4 planes[6];  // world space; inside where dot(p, xyz) + w >= 0 for all six
};

static const uint kGroup = 1024;
static const uint kInstanceBytes = 240;
static const uint kInstanceJointsOffset = 120;  // the first data row, the joint count
static const uint kJointRows = 6;

groupshared uint g_sum[kGroup];
groupshared uint g_base;

// An affine transform as three rows: component j of the result is dot(float4(p, 1), row[j]).
struct Affine
{
    float4 row[3];
};

Affine compose(Affine outer, Affine inner)
{
    Affine r;
    for (uint j = 0; j < 3; ++j)
    {
        const float4 o = outer.row[j];
        r.row[j] = o.x * inner.row[0] + o.y * inner.row[1] + o.z * inner.row[2] + float4(0.0, 0.0, 0.0, o.w);
    }
    return r;
}

// The inverse of an affine transform; false for a singular one.
bool invert(Affine a, out Affine inverse)
{
    const float3 r0 = a.row[0].xyz, r1 = a.row[1].xyz, r2 = a.row[2].xyz;
    const float3 c0 = cross(r1, r2);
    const float det = dot(r0, c0);
    inverse.row[0] = float4(0.0, 0.0, 0.0, 0.0);
    inverse.row[1] = float4(0.0, 0.0, 0.0, 0.0);
    inverse.row[2] = float4(0.0, 0.0, 0.0, 0.0);
    if (abs(det) < 1e-12)
        return false;
    const float k = 1.0 / det;
    // The inverse of the 3 by 3 part has the cofactors' columns as its rows.
    const float3 i0 = c0 * k;
    const float3 i1 = cross(r2, r0) * k;
    const float3 i2 = cross(r0, r1) * k;
    const float3 t = float3(a.row[0].w, a.row[1].w, a.row[2].w);
    const float3 m0 = float3(i0.x, i1.x, i2.x);
    const float3 m1 = float3(i0.y, i1.y, i2.y);
    const float3 m2 = float3(i0.z, i1.z, i2.z);
    inverse.row[0] = float4(m0, -dot(m0, t));
    inverse.row[1] = float4(m1, -dot(m1, t));
    inverse.row[2] = float4(m2, -dot(m2, t));
    return true;
}

Affine loadAffine(uint buffer, uint address)
{
    Affine a;
    a.row[0] = asfloat(g_buffers[buffer].Load4(address));
    a.row[1] = asfloat(g_buffers[buffer].Load4(address + 16));
    a.row[2] = asfloat(g_buffers[buffer].Load4(address + 32));
    return a;
}

// Places and fades one decal; false when it is not drawn this frame.
bool place(CullConstants c, FrameConstants f, uint slot, out DecalItem item, out FroxelBounds bounds)
{
    const DecalRecord r = g_buffers[push.records].Load<DecalRecord>(slot * kDecalRecordBytes);
    item = {};
    bounds = {};

    // The age: not yet added (a clock that went back), faded out, or past its lifetime.
    const float age = push.time - r.time.x;
    float opacity = r.colour.a;
    if (r.time.y > 0.0)
    {
        if (age >= r.time.y)
            return false;
        if (age > r.time.z)
            opacity *= saturate((r.time.y - age) / max(r.time.y - r.time.z, 1e-3));
    }

    Affine box;
    box.row[0] = r.place[0];
    box.row[1] = r.place[1];
    box.row[2] = r.place[2];
    if (r.owner.x != kDecalNoOwner)
    {
        if (r.owner.x >= push.instanceRows)
            return false;
        const uint at = r.owner.x * kInstanceBytes;
        Affine owner = loadAffine(push.instances, at);
        const uint2 joints = g_buffers[push.instances].Load2(at + kInstanceJointsOffset);
        if (r.owner.y != kDecalNoJoint && r.owner.y < joints.y)
            owner = loadAffine(push.data, (joints.x + r.owner.y * kJointRows) * 16);
        box = compose(owner, box);
    }

    const float3 centre = float3(box.row[0].w, box.row[1].w, box.row[2].w);
    const float3 axisX = float3(box.row[0].x, box.row[1].x, box.row[2].x);
    const float3 axisY = float3(box.row[0].y, box.row[1].y, box.row[2].y);
    const float3 axisZ = float3(box.row[0].z, box.row[1].z, box.row[2].z);
    for (uint i = 0; i < 6; ++i)
    {
        const float4 plane = c.planes[i];
        const float reach = abs(dot(plane.xyz, axisX)) + abs(dot(plane.xyz, axisY)) + abs(dot(plane.xyz, axisZ));
        if (dot(plane.xyz, centre) + plane.w + reach < 0.0)
            return false;
    }
    if (r.fade.w > 0.0)
    {
        const float distance = length(centre - f.cameraPosition.xyz);
        if (distance >= r.fade.w)
            return false;
        if (distance > r.fade.z)
            opacity *= saturate((r.fade.w - distance) / max(r.fade.w - r.fade.z, 1e-3));
    }
    if (opacity <= 0.0)
        return false;

    Affine toBox;
    if (!invert(box, toBox))
        return false;
    item.toBox[0] = toBox.row[0];
    item.toBox[1] = toBox.row[1];
    item.toBox[2] = toBox.row[2];
    item.axis = float4(normalize(axisY), opacity);
    item.uv = r.uv;
    item.colour = float4(r.colour.rgb, r.surface.z);
    item.surface = float4(r.surface.x, r.surface.y, r.fade.x, r.fade.y);
    item.refs = uint4(r.textures.x, r.textures.y, r.owner.x, 0);
    bounds.centre = float4(centre, 0.0);
    bounds.axisX = float4(axisX, 0.0);
    bounds.axisY = float4(axisY, 0.0);
    bounds.axisZ = float4(axisZ, 0.0);
    return true;
}

[shader("compute")]
[numthreads(1024, 1, 1)]
void csCull(uint3 tid : SV_GroupThreadID)
{
    const uint t = tid.x;
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const CullConstants c = g_buffers[push.constants].Load<CullConstants>(push.constantsOffset);
    if (t == 0)
        g_base = 0;
    GroupMemoryBarrierWithGroupSync();
    for (uint chunk = 0; chunk < push.orderCount; chunk += kGroup)
    {
        const uint at = chunk + t;
        DecalItem item = {};
        FroxelBounds bounds = {};
        bool kept = false;
        if (at < push.orderCount)
            kept = place(c, f, g_buffers[push.order].Load(at * 4), item, bounds);
        // The group's inclusive prefix sum of the kept decals (Hillis and Steele).
        g_sum[t] = kept ? 1u : 0u;
        GroupMemoryBarrierWithGroupSync();
        for (uint step = 1; step < kGroup; step <<= 1)
        {
            const uint add = t >= step ? g_sum[t - step] : 0u;
            GroupMemoryBarrierWithGroupSync();
            g_sum[t] += add;
            GroupMemoryBarrierWithGroupSync();
        }
        if (kept)
        {
            const uint slot = g_base + g_sum[t] - 1;
            g_rw[push.items].Store<DecalItem>(slot * kDecalItemBytes, item);
            g_rw[push.bounds].Store<FroxelBounds>(slot * 64, bounds);
        }
        GroupMemoryBarrierWithGroupSync();
        if (t == kGroup - 1)
            g_base += g_sum[t];
        GroupMemoryBarrierWithGroupSync();
    }
    if (t == 0)
        g_rw[push.countBuffer].Store(push.countOffset, g_base);
}
