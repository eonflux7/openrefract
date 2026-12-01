// rend-rewrite M4.3: texture composition (Texture/Compose.h). One mip level of a BC1 texture made
// from a grid of source textures: each thread reads the 16 texels of one 4x4 block from its cell's
// sources and encodes the block, writing it to a buffer that the caller copies into the texture.
// Native (README, Rules).
import bindless;

// The bindless table's buffer binding (bindless.slang), declared writable for the encoded blocks.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Compose.cpp, CellRecord: per cell its two sources (bindless 2D indices, 0 absent), its
// orientation (kSwap, kFlipU, kFlipV) and its layer mask.
struct CellRecord
{
    uint4 cell;
};

static const uint kSwap = 1;
static const uint kFlipU = 2;
static const uint kFlipV = 4;

static const uint kColour = 0;
static const uint kWeights = 1;
static const uint kMaxLayers = 8;

// Compose.cpp, Push.
struct Push
{
    uint cells;      // the cell records (bindless buffer)
    uint output;     // the blocks, slice after slice (bindless buffer, written through g_rw)
    uint columns;    // cells along u and v
    uint rows;
    uint cellSize;   // texels per cell side at this mip level, at least 4
    uint kind;       // kColour or kWeights
    uint slices;     // output slices (weights: ceil(layers / 3); colour: 1)
    uint layerCount; // weights
    uint layerTable; // weights: per layer 4 bits, its source (bit 3) and channel (bits 0-1)
    uint sampler;    // bilinear, clamped (bindless sampler)
    uint normals;    // the cosine's normals (bindless 2D: the unit normal's x and z); 0: no division
    uint channel;    // the channel divided by the cosine
    float4 absent;   // colour: the value of a cell without a source
    float4 place;    // the cosine: this mip's texel (0, 0) world x and z, and the texels' spacing
    float4 normalMap;  // the cosine: the normals' u = x * [0] + [1], v = z * [2] + [3]
    float4 direction;  // the cosine: xyz towards the light; w the smallest cosine divided by
};

[[vk::push_constant]] ConstantBuffer<Push> push;

float channel(float4 t, uint c)
{
    return c == 0 ? t.r : c == 1 ? t.g : c == 2 ? t.b : t.a;
}

// The source coordinate of a point at `uv` (0 to 1 across the cell, u along the texture's x).
float2 oriented(float2 uv, uint orientation)
{
    if ((orientation & kSwap) != 0)
        uv = uv.yx;
    if ((orientation & kFlipU) != 0)
        uv.x = 1.0 - uv.x;
    if ((orientation & kFlipV) != 0)
        uv.y = 1.0 - uv.y;
    return uv;
}

// One texel of mip `level` of a source, by its normalised coordinate.
float4 texel(uint source, float2 uv, uint level)
{
    uint w, h, levels;
    g_textures2D[source].GetDimensions(0, w, h, levels);
    level = min(level, levels - 1);
    g_textures2D[source].GetDimensions(level, w, h, levels);
    const int2 t = clamp(int2(floor(uv * float2(w, h))), int2(0, 0), int2(int(w) - 1, int(h) - 1));
    return g_textures2D[source].Load(int3(t, int(level)));
}

// The weights of every layer at a source point, masked and normalised to sum to 1 (all 0 where none
// is left).
void weightsAt(uint4 cell, float2 uv, uint level, bool filtered, out float w[kMaxLayers])
{
    float4 maps[2];
    for (uint s = 0; s < 2; ++s)
    {
        const uint source = s == 0 ? cell.x : cell.y;
        if (source == 0)
            maps[s] = float4(0.0, 0.0, 0.0, 0.0);
        else if (filtered)
            maps[s] = g_textures2D[source].SampleLevel(g_samplers[push.sampler], uv, 0.0);
        else
            maps[s] = texel(source, uv, level);
    }
    float total = 0.0;
    for (uint i = 0; i < kMaxLayers; ++i)
    {
        const uint entry = (push.layerTable >> (i * 4)) & 0xF;
        float v = 0.0;
        if (i < push.layerCount && (cell.w & (1u << i)) != 0)
            v = saturate(channel(maps[(entry >> 3) & 1], entry & 3));
        w[i] = v;
        total += v;
    }
    const float k = total > 0.0 ? 1.0 / total : 0.0;
    for (uint i = 0; i < kMaxLayers; ++i)
        w[i] *= k;
}

// Layers 3 * slice to 3 * slice + 2 of `w`, 0 past the last.
float3 sliceOf(float w[kMaxLayers], uint slice)
{
    float3 o = float3(0.0, 0.0, 0.0);
    for (uint k = 0; k < 3; ++k)
    {
        const uint i = slice * 3 + k;
        if (i < kMaxLayers)
            o[k] = w[i];
    }
    return o;
}

// The value one output texel takes: for colour the source's colour, for weights the three layers of
// `slice`. `uv` is the texel's centre in the cell, `texels` the source texels per output texel.
float3 value(uint4 cell, float2 uv, uint slice)
{
    const uint primary = cell.x != 0 ? cell.x : cell.y;
    if (primary == 0)
        return push.kind == kColour ? push.absent.rgb : float3(0.0, 0.0, 0.0);
    uint w, h, levels;
    g_textures2D[primary].GetDimensions(0, w, h, levels);
    const float footprint = float(max(w, h)) / float(push.cellSize);
    const float2 at = oriented(uv, cell.z);

    // A source no finer than the output: filtered at its finest level.
    if (footprint <= 1.0)
    {
        if (push.kind == kColour)
            return g_textures2D[cell.x].SampleLevel(g_samplers[push.sampler], at, 0.0).rgb;
        float l[kMaxLayers];
        weightsAt(cell, at, 0, true, l);
        return sliceOf(l, slice);
    }

    // A finer one: its own level of the same density if it has it, else the box of texels of its
    // coarsest level under the output texel. Sizes that are not powers of two in ratio take the
    // source's trilinear filter.
    const float lod = log2(footprint);
    const uint level = min(uint(floor(lod + 1e-4)), levels - 1);
    const float n = footprint / float(1u << level);
    const uint box = uint(round(n));
    if (abs(n - float(box)) > 1e-3)
    {
        if (push.kind == kColour)
            return g_textures2D[cell.x].SampleLevel(g_samplers[push.sampler], at, lod).rgb;
        float l[kMaxLayers];
        weightsAt(cell, at, 0, true, l);
        return sliceOf(l, slice);
    }
    uint lw, lh, unused;
    g_textures2D[primary].GetDimensions(level, lw, lh, unused);
    const float2 size = float2(lw, lh);
    const float2 first = floor(at * size - 0.5 * float(box) + 0.5);
    float3 sum = float3(0.0, 0.0, 0.0);
    for (uint y = 0; y < box; ++y)
        for (uint x = 0; x < box; ++x)
        {
            const float2 p = (first + float2(x, y) + 0.5) / size;
            if (push.kind == kColour)
                sum += texel(cell.x, p, level).rgb;
            else
            {
                float l[kMaxLayers];
                weightsAt(cell, p, level, false, l);
                sum += sliceOf(l, slice);
            }
        }
    return sum / float(box * box);
}

// RGB 5:6:5 and back, as the hardware expands it.
uint pack565(float3 c)
{
    const uint3 q = uint3(round(saturate(c) * float3(31.0, 63.0, 31.0)));
    return (q.r << 11) | (q.g << 5) | q.b;
}

float3 unpack565(uint v)
{
    const uint r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    return float3(float((r << 3) | (r >> 2)), float((g << 2) | (g >> 4)), float((b << 3) | (b >> 2))) / 255.0;
}

// A BC1 block of 16 colours (row by row) in four-colour mode: the endpoints span the colours'
// bounding box along the diagonal their covariance points along, each texel takes the nearest of
// the four palette colours.
uint2 encode(float3 c[16])
{
    float3 lo = c[0], hi = c[0], mean = float3(0.0, 0.0, 0.0);
    for (uint i = 0; i < 16; ++i)
    {
        lo = min(lo, c[i]);
        hi = max(hi, c[i]);
        mean += c[i];
    }
    mean /= 16.0;
    // The reference axis is the channel of widest range; a channel that falls as it rises runs the
    // other way along the diagonal.
    const float3 range = hi - lo;
    const uint ref = range.g >= range.r && range.g >= range.b ? 1u : range.r >= range.b ? 0u : 2u;
    float3 cov = float3(0.0, 0.0, 0.0);
    for (uint i = 0; i < 16; ++i)
    {
        const float3 d = c[i] - mean;
        cov += d * d[ref];
    }
    float3 a = hi, b = lo;
    for (uint k = 0; k < 3; ++k)
        if (cov[k] < 0.0)
        {
            const float t = a[k];
            a[k] = b[k];
            b[k] = t;
        }
    uint e0 = pack565(a), e1 = pack565(b);
    if (e0 == e1)
        return uint2(e0 | (e1 << 16), 0u);  // one colour: every index 0
    if (e0 < e1)
    {
        const uint t = e0;
        e0 = e1;
        e1 = t;
    }
    const float3 p0 = unpack565(e0), p1 = unpack565(e1);
    const float3 palette[4] = {p0, p1, (2.0 * p0 + p1) / 3.0, (p0 + 2.0 * p1) / 3.0};
    uint indices = 0;
    for (uint i = 0; i < 16; ++i)
    {
        uint best = 0;
        float bestDistance = 1e30;
        for (uint k = 0; k < 4; ++k)
        {
            const float3 d = c[i] - palette[k];
            const float distance = dot(d, d);
            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = k;
            }
        }
        indices |= best << (2 * i);
    }
    return uint2(e0 | (e1 << 16), indices);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csCompose(uint3 id : SV_DispatchThreadID)
{
    const uint blocksPerCell = push.cellSize / 4;
    const uint blocksX = push.columns * blocksPerCell;
    const uint blocksY = push.rows * blocksPerCell;
    if (id.x >= blocksX || id.y >= blocksY || id.z >= push.slices)
        return;
    const uint2 cellIndex = id.xy / blocksPerCell;
    const uint4 cell = g_buffers[push.cells].Load<CellRecord>((cellIndex.y * push.columns + cellIndex.x) * 16).cell;
    const uint2 firstTexel = (id.xy % blocksPerCell) * 4;
    float3 c[16];
    for (uint i = 0; i < 16; ++i)
    {
        const float2 local = float2(firstTexel + uint2(i & 3, i >> 2)) + 0.5;
        c[i] = value(cell, local / float(push.cellSize), id.z);
    }
    // The cosine's division (M6.6): the channel over the cosine at each texel's world point.
    if (push.kind == kColour && push.normals != 0)
        for (uint i = 0; i < 16; ++i)
        {
            const float2 t = float2(id.xy * 4 + uint2(i & 3, i >> 2));
            const float2 xz = push.place.xy + t * push.place.zw;
            const float2 uv = float2(xz.x * push.normalMap.x + push.normalMap.y, xz.y * push.normalMap.z + push.normalMap.w);
            const float2 nxz = g_textures2D[push.normals].SampleLevel(g_samplers[push.sampler], uv, 0.0).rg;
            const float3 n = float3(nxz.x, sqrt(saturate(1.0 - dot(nxz, nxz))), nxz.y);
            const float cosine = max(dot(n, push.direction.xyz), push.direction.w);
            c[i][push.channel] = saturate(c[i][push.channel] / cosine);
        }
    const uint block = (id.z * blocksY + id.y) * blocksX + id.x;
    g_rw[push.output].Store2(block * 8, encode(c));
}
