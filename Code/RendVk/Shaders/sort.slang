// rend-rewrite M5.2: the GPU scene's sort of blended draws (GpuScene/GpuScene.cpp, sortBlended). A
// least-significant-digit radix sort of 32-bit keys with a 32-bit value each, eight bits a pass, in
// four passes that alternate between two pairs of buffers, so the result lands where the keys
// started; then the draws in sorted order (csEmit). Only the keys the frame produced are sorted: the
// count is read from a buffer the culling pass wrote, and every dispatch is sized for the capacity,
// its workgroups past the count returning at once. Each pass is stable, so the sort is.
//
// A pass: csCount makes each tile's histogram of the pass's digit (a tile is kTileKeys keys, one
// workgroup); csScan turns the histograms into each tile's first place for each digit (digits in
// order, tiles in order within a digit); csScatter moves each tile's keys to their places, ranking
// keys of the same digit by their order in the tile. Native (README, Rules).

[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

struct SortPush
{
    uint keysIn;       // bindless buffer indices; keys and values are 4 bytes each
    uint valuesIn;
    uint keysOut;
    uint valuesOut;
    uint histogram;    // 256 words per tile, digit-major: digit d of tile t at (d * tiles + t)
    uint countBuffer;  // the number of keys, at byte countOffset
    uint countOffset;
    uint shift;        // the pass's digit: (key >> shift) & 255
    uint tiles;        // the capacity in tiles
    uint records;      // csEmit: the draw records (16 bytes: instance, part, dither window)
    uint parts;        // csEmit: the scene's part table (32 bytes a part; index count at byte 12)
    uint args;         // csEmit: the indirect draws (16 bytes each)
};
[[vk::push_constant]] ConstantBuffer<SortPush> push;

static const uint kThreads = 256;
static const uint kTileKeys = 1024;
static const uint kDigits = 256;

groupshared uint s_counts[kDigits];
groupshared uint s_digits[kThreads];

uint keyCount()
{
    return min(g_rw[push.countBuffer].Load(push.countOffset), push.tiles * kTileKeys);
}

[shader("compute")]
[numthreads(256, 1, 1)]
void csCount(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    const uint count = keyCount();
    const uint tile = group.x;
    const uint t = local.x;
    s_counts[t] = 0;
    GroupMemoryBarrierWithGroupSync();
    if (tile * kTileKeys < count)
    {
        for (uint k = 0; k < kTileKeys / kThreads; ++k)
        {
            const uint i = tile * kTileKeys + k * kThreads + t;
            if (i < count)
            {
                const uint digit = (g_rw[push.keysIn].Load(i * 4) >> push.shift) & 0xFF;
                InterlockedAdd(s_counts[digit], 1);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (tile * kTileKeys < count)
        g_rw[push.histogram].Store((t * push.tiles + tile) * 4, s_counts[t]);
}

// One workgroup: thread d sums digit d over the tiles in use, then the digits' totals are scanned.
[shader("compute")]
[numthreads(256, 1, 1)]
void csScan(uint3 local : SV_GroupThreadID)
{
    const uint count = keyCount();
    const uint used = (count + kTileKeys - 1) / kTileKeys;
    const uint d = local.x;
    uint total = 0;
    for (uint tile = 0; tile < used; ++tile)
    {
        const uint at = (d * push.tiles + tile) * 4;
        const uint n = g_rw[push.histogram].Load(at);
        g_rw[push.histogram].Store(at, total);
        total += n;
    }
    s_counts[d] = total;
    GroupMemoryBarrierWithGroupSync();
    if (d == 0)
    {
        uint running = 0;
        for (uint i = 0; i < kDigits; ++i)
        {
            const uint n = s_counts[i];
            s_counts[i] = running;
            running += n;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const uint base = s_counts[d];
    for (uint tile = 0; tile < used; ++tile)
    {
        const uint at = (d * push.tiles + tile) * 4;
        g_rw[push.histogram].Store(at, g_rw[push.histogram].Load(at) + base);
    }
}

[shader("compute")]
[numthreads(256, 1, 1)]
void csScatter(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    const uint count = keyCount();
    const uint tile = group.x;
    const uint t = local.x;
    if (tile * kTileKeys >= count)
        return;  // uniform across the workgroup
    s_counts[t] = g_rw[push.histogram].Load((t * push.tiles + tile) * 4);
    GroupMemoryBarrierWithGroupSync();
    for (uint k = 0; k < kTileKeys / kThreads; ++k)
    {
        const uint i = tile * kTileKeys + k * kThreads + t;
        const bool valid = i < count;
        uint key = 0;
        uint value = 0;
        uint digit = 0xFFFFFFFF;
        if (valid)
        {
            key = g_rw[push.keysIn].Load(i * 4);
            value = g_rw[push.valuesIn].Load(i * 4);
            digit = (key >> push.shift) & 0xFF;
        }
        s_digits[t] = digit;
        GroupMemoryBarrierWithGroupSync();
        if (valid)
        {
            uint rank = 0;
            for (uint j = 0; j < t; ++j)
                rank += s_digits[j] == digit ? 1 : 0;
            const uint place = s_counts[digit] + rank;
            g_rw[push.keysOut].Store(place * 4, key);
            g_rw[push.valuesOut].Store(place * 4, value);
        }
        GroupMemoryBarrierWithGroupSync();
        // Thread t advances digit t's place past this chunk's keys of that digit.
        uint seen = 0;
        for (uint j = 0; j < kThreads; ++j)
            seen += s_digits[j] == t ? 1 : 0;
        s_counts[t] += seen;
        GroupMemoryBarrierWithGroupSync();
    }
}

// A quad record (GpuScene.h, kQuadRecord, M5.9): the particles' draws, six vertices each.
static const uint kQuadRecord = 0x80000000;
static const uint kQuadRun = 64;

bool isQuad(uint place)
{
    const uint record = g_rw[push.valuesIn].Load(place * 4);
    return (g_rw[push.records].Load(record * 16) & kQuadRecord) != 0;
}

// The draws in sorted order: draw i is the record its value names, as many vertices as its part has
// indices, its record's index as its first instance (blended.slang). Since M5.9 a run of quad records
// is one draw of a quad per instance, at most kQuadRun of them and never across a multiple of
// kQuadRun places, its first instance its first place with kQuadRecord set; the places it covers
// after its first write empty draws.
[shader("compute")]
[numthreads(64, 1, 1)]
void csEmit(uint3 id : SV_DispatchThreadID)
{
    const uint count = keyCount();
    const uint i = id.x;
    if (i >= count)
        return;
    const uint record = g_rw[push.valuesIn].Load(i * 4);
    const uint first = g_rw[push.records].Load(record * 16);
    if ((first & kQuadRecord) != 0)
    {
        if (i % kQuadRun != 0 && isQuad(i - 1))
        {
            g_rw[push.args].Store4(i * 16, uint4(0, 0, 0, 0));
            return;
        }
        uint n = 1;
        while (i + n < count && (i + n) % kQuadRun != 0 && isQuad(i + n))
            ++n;
        g_rw[push.args].Store4(i * 16, uint4(6, n, 0, kQuadRecord | i));
        return;
    }
    const uint part = g_rw[push.records].Load(record * 16 + 4);
    const uint indexCount = g_rw[push.parts].Load(part * 32 + 12);
    g_rw[push.args].Store4(i * 16, uint4(indexCount, 1, 0, record));
}
