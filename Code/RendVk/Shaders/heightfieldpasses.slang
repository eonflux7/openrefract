// rend-rewrite M4.2: the heightfield's own passes (Heightfield/Heightfield.cpp): the normals
// computed from a region's heights, the ground queried at points (heightfield::query), and the
// debug view that draws the regions' grids as lines (BF2_REND_VK_HEIGHTFIELD_DEBUG). Native
// (README, Rules).
import bindless;
import frame;
import heightfield;

// The bindless table's buffer binding (bindless.slang), declared writable for the query's results.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Heightfield.cpp, NormalsPush.
struct NormalsPush
{
    uint heights;      // the region's height texture (bindless 2D)
    uint normals;      // its normal texture's mip 0 (storage)
    uint columns;
    uint rows;
    float2 spacing;    // metres between samples along x and z
    float heightScale; // metres per unit of the stored height
    uint split;        // kSplit*
    int2 first;        // the samples to compute: from `first` up to, not including, `last`
    int2 last;
};

// Heightfield.cpp, MipPush.
struct MipPush
{
    uint source;   // the normal texture's mip `level - 1` (storage)
    uint target;   // its mip `level` (storage)
    uint2 sourceSize;
    uint2 targetSize;
};

// Heightfield.cpp, DebugPush.
struct DebugPush
{
    uint frameBuffer;  // the frame constants (frame.slang, loadFrame)
    uint frameOffset;
    uint table;        // the region table (heightfield.slang)
    uint region;
    int2 first;        // the window's first sample
    uint window;       // samples per side of the window
    float lift;        // metres the lines are drawn above the ground
};

// Heightfield.cpp, QueryPush.
struct QueryPush
{
    uint table;    // the region table
    uint points;   // world x and z per point, floats (bindless buffer)
    uint results;  // per point: the height (float) and the region (int, -1 for none)
    uint count;
};

[[vk::push_constant]] ConstantBuffer<NormalsPush> normalsPush;
[[vk::push_constant]] ConstantBuffer<DebugPush> debugPush;
[[vk::push_constant]] ConstantBuffer<QueryPush> queryPush;
[[vk::push_constant]] ConstantBuffer<MipPush> mipPush;

// The storage binding declared with the normals' format, so the mip above can be read (a typed
// read needs no device feature); only the normal textures' mips are read through it.
[[vk::binding(6, 0)]] [format("rg16f")] RWTexture2D<float2> g_storageNormals[];

float sampleHeight(int2 s)
{
    return g_textures2D[normalsPush.heights].Load(int3(s, 0)).x * normalsPush.heightScale;
}

// The corners of a square's two triangles, as offsets from its sample (0, 0) corner.
void squareTriangles(uint split, out int2 t[6])
{
    if (split == kSplitMainDiagonal)
    {
        t[0] = int2(0, 0); t[1] = int2(1, 0); t[2] = int2(1, 1);
        t[3] = int2(0, 0); t[4] = int2(1, 1); t[5] = int2(0, 1);
    }
    else
    {
        t[0] = int2(0, 0); t[1] = int2(1, 0); t[2] = int2(0, 1);
        t[3] = int2(1, 1); t[4] = int2(1, 0); t[5] = int2(0, 1);
    }
}

// The normal of each sample: the sum of the face normals of the grid triangles that meet at it,
// each weighted by its area (all have the same area seen from above), as the region's split
// divides the squares. Squares outside the grid are left out, so an edge sample takes the
// triangles inside only. Written as x and z; y is positive.
[shader("compute")]
[numthreads(8, 8, 1)]
void csNormals(uint3 id : SV_DispatchThreadID)
{
    const NormalsPush p = normalsPush;
    const int2 v = p.first + int2(id.xy);
    if (any(v >= p.last))
        return;
    const int2 size = int2(p.columns, p.rows);
    const float hv = sampleHeight(v);
    int2 t[6];
    squareTriangles(p.split, t);
    float3 sum = float3(0.0);
    for (int j = -1; j <= 0; ++j)
        for (int i = -1; i <= 0; ++i)
        {
            const int2 square = v + int2(i, j);
            if (any(square < 0) || any(square + 1 >= size))
                continue;
            for (int k = 0; k < 6; k += 3)
            {
                const int2 a = square + t[k], b = square + t[k + 1], c = square + t[k + 2];
                if (!all(a == v) && !all(b == v) && !all(c == v))
                    continue;  // a triangle of the square that does not meet the sample
                const float3 pa = float3(float2(a - v) * p.spacing, sampleHeight(a) - hv).xzy;
                const float3 pb = float3(float2(b - v) * p.spacing, sampleHeight(b) - hv).xzy;
                const float3 pc = float3(float2(c - v) * p.spacing, sampleHeight(c) - hv).xzy;
                float3 n = cross(pb - pa, pc - pa);
                sum += n.y < 0.0 ? -n : n;
            }
        }
    const float3 n = sum.y > 0.0 ? normalize(sum) : float3(0.0, 1.0, 0.0);
    g_storage[p.normals].Store(v, float4(n.x, n.z, 0.0, 0.0));
}

// One mip of the normals from the one above: the average of the unit normals over the texel's
// footprint (a 2x2 tent of bilinear reads, as the texels' centres map from one level onto the other,
// so odd sizes stay aligned), renormalised. Written as x and z; y is positive.
float3 mipNormal(int2 t)
{
    const int2 c = clamp(t, int2(0), int2(mipPush.sourceSize) - 1);
    const float2 n = g_storageNormals[mipPush.source][c];
    return float3(n.x, sqrt(saturate(1.0 - dot(n, n))), n.y);
}

float3 mipBilinear(float2 p)
{
    const float2 f = p - floor(p);
    const int2 i = int2(floor(p));
    return lerp(lerp(mipNormal(i), mipNormal(i + int2(1, 0)), f.x),
                lerp(mipNormal(i + int2(0, 1)), mipNormal(i + int2(1, 1)), f.x), f.y);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csNormalsMip(uint3 id : SV_DispatchThreadID)
{
    const MipPush p = mipPush;
    if (any(id.xy >= p.targetSize))
        return;
    // The texel's centre in the source's texels, and a quarter of a target texel either way.
    const float2 ratio = float2(p.sourceSize) / float2(p.targetSize);
    const float2 centre = (float2(id.xy) + 0.5) * ratio - 0.5;
    const float2 reach = ratio * 0.25;
    float3 sum = mipBilinear(centre + float2(-reach.x, -reach.y)) + mipBilinear(centre + float2(reach.x, -reach.y)) +
                 mipBilinear(centre + float2(-reach.x, reach.y)) + mipBilinear(centre + float2(reach.x, reach.y));
    const float3 n = sum.y > 0.0 ? normalize(sum) : float3(0.0, 1.0, 0.0);
    g_storage[p.target].Store(id.xy, float4(n.x, n.z, 0.0, 0.0));
}

// The ground at each point: the height of the covering region of highest priority (the first of
// them in the table on a tie).
[shader("compute")]
[numthreads(64, 1, 1)]
void csQuery(uint3 id : SV_DispatchThreadID)
{
    const QueryPush p = queryPush;
    if (id.x >= p.count)
        return;
    const float2 xz = asfloat(g_buffers[p.points].Load2(id.x * 8));
    int best = -1;
    int bestPriority = 0;
    float height = 0.0;
    const uint count = heightRegionCount(p.table);
    for (uint i = 0; i < count; ++i)
    {
        const HeightRegion r = loadHeightRegion(p.table, i);
        if (regionCovers(r, xz) && (best < 0 || r.params.x > bestPriority))
        {
            best = int(i);
            bestPriority = r.params.x;
            height = regionHeight(r, xz);
        }
    }
    g_rw[p.results].Store2(id.x * 8, uint2(asuint(height), uint(best)));
}

struct DebugOut
{
    float4 position : SV_Position;
    float3 colour : COLOR0;
    float hidden : TEXCOORD0;  // above 0 where a region of higher priority covers the line
};

// Lines along x and z between neighbouring samples of a window of the region around the camera,
// two vertices per line, two lines per sample: at the samples' own heights, lifted by `lift`.
[shader("vertex")]
DebugOut debugVs(uint id : SV_VertexID)
{
    const DebugPush p = debugPush;
    const FrameConstants f = loadFrame(p.frameBuffer, p.frameOffset);
    const HeightRegion r = loadHeightRegion(p.table, p.region);
    const uint segment = id >> 1;
    const uint cell = segment >> 1;
    const int2 along = (segment & 1) != 0 ? int2(0, 1) : int2(1, 0);
    const int2 start = p.first + int2(cell % p.window, cell / p.window);
    const int2 s = (id & 1) != 0 ? start + along : start;

    DebugOut o;
    const int2 size = int2(r.textures.zw);
    if (any(start < 0) || any(start + along >= size))
    {
        o.position = float4(0.0, 0.0, -1.0, 1.0);  // outside the grid: clipped
        o.colour = float3(0.0);
        o.hidden = 1.0;
        return o;
    }
    const float2 xz = regionSampleWorld(r, s);
    o.position = worldToClip(f, float3(xz.x, regionSampleHeight(r, s) + p.lift, xz.y));
    o.colour = regionSampleNormal(r, s) * 0.5 + 0.5;
    if (p.region != 0)
        o.colour *= 0.6;

    // The line's midpoint decides for both of its ends.
    const float2 middle = regionSampleWorld(r, start) + float2(along) * r.scale.xy * 0.5;
    o.hidden = 0.0;
    const uint count = heightRegionCount(p.table);
    for (uint i = 0; i < count; ++i)
    {
        const HeightRegion other = loadHeightRegion(p.table, i);
        if (other.params.x > r.params.x && regionCovers(other, middle))
            o.hidden = 1.0;
    }
    return o;
}

[shader("fragment")]
float4 debugPs(DebugOut i) : SV_Target0
{
    if (i.hidden > 0.0)
        discard;
    return float4(i.colour, 1.0);
}
