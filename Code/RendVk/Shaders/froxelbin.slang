// rend-rewrite M5.8: bins a list's items into the froxel grid of a view (Froxel/Froxel.h, List::bin).
//
// One thread per item, up to the count its producer wrote. Each projects its box's eight corners with
// the frame's camera: the tiles their screen rectangle covers (every tile when a corner lies before
// the near plane) and the slices their view depths cover get the item's bit, in the tiles' and the
// slices' words, which the caller zeroed. An item wholly behind the near plane or off screen sets
// none. Native (README, Rules).
import bindless;
import frame;
import froxel;

// The bindless table's buffer binding (bindless.slang), declared writable: the bits are written
// through it.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Froxel.cpp, BinPush.
struct BinPush
{
    uint frameBuffer;   // the view's frame constants (frame.slang)
    uint frameOffset;
    uint bounds;        // FroxelBounds per item, from byte boundsOffset
    uint boundsOffset;
    uint countBuffer;   // the item count, a word at countOffset
    uint countOffset;
    uint tileBits;      // the list's words (FroxelList)
    uint sliceBits;
    uint words;
    uint capacity;
    uint pad0;
    uint pad1;
    FroxelGrid grid;
};
[[vk::push_constant]] ConstantBuffer<BinPush> push;

void setBit(uint buffer, uint word, uint bit)
{
    uint ignored;
    g_rw[buffer].InterlockedOr(word * 4, bit, ignored);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csBin(uint3 id : SV_DispatchThreadID)
{
    const uint count = min(g_buffers[push.countBuffer].Load(push.countOffset), push.capacity);
    const uint item = id.x;
    if (item >= count)
        return;
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const FroxelBounds b = g_buffers[push.bounds].Load<FroxelBounds>(push.boundsOffset + item * 64);
    const float nearPlane = push.grid.depth.x;

    float2 lo = float2(1e30, 1e30);
    float2 hi = float2(-1e30, -1e30);
    float depthLo = 1e30;
    float depthHi = -1e30;
    bool crossesNear = false;
    for (uint i = 0; i < 8; ++i)
    {
        const float3 corner = b.centre.xyz + ((i & 1) != 0 ? b.axisX.xyz : -b.axisX.xyz) +
                              ((i & 2) != 0 ? b.axisY.xyz : -b.axisY.xyz) + ((i & 4) != 0 ? b.axisZ.xyz : -b.axisZ.xyz);
        const float depth = dot(float4(corner, 1.0), f.worldToView[2]);
        depthLo = min(depthLo, depth);
        depthHi = max(depthHi, depth);
        if (depth < nearPlane)
        {
            crossesNear = true;
            continue;
        }
        const float4 clip = worldToClip(f, corner);
        const float2 pixel = (clip.xy / clip.w * 0.5 + 0.5) * f.target.xy;
        lo = min(lo, pixel);
        hi = max(hi, pixel);
    }
    if (depthHi < nearPlane)
        return;
    if (crossesNear)
    {
        lo = float2(0.0, 0.0);
        hi = f.target.xy;
    }
    if (hi.x < 0.0 || hi.y < 0.0 || lo.x > f.target.x || lo.y > f.target.y)
        return;
    const int2 t0 = int2(clamp(floor(lo * push.grid.tile.xy), float2(0.0, 0.0), float2(kFroxelTilesX - 1, kFroxelTilesY - 1)));
    const int2 t1 = int2(clamp(floor(hi * push.grid.tile.xy), float2(0.0, 0.0), float2(kFroxelTilesX - 1, kFroxelTilesY - 1)));
    const float sliceLo = log2(max(depthLo, nearPlane)) * push.grid.tile.z + push.grid.tile.w;
    const float sliceHi = log2(max(depthHi, nearPlane)) * push.grid.tile.z + push.grid.tile.w;
    const uint s0 = uint(clamp(sliceLo, 0.0, float(kFroxelSlices - 1)));
    const uint s1 = uint(clamp(sliceHi, 0.0, float(kFroxelSlices - 1)));

    const uint word = item / 32;
    const uint bit = 1u << (item % 32);
    for (int y = t0.y; y <= t1.y; ++y)
        for (int x = t0.x; x <= t1.x; ++x)
            setBit(push.tileBits, uint(y * int(kFroxelTilesX) + x) * push.words + word, bit);
    for (uint s = s0; s <= s1; ++s)
        setBit(push.sliceBits, s * push.words + word, bit);
}
