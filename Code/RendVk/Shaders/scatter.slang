// rend-rewrite M5.6: the scatter's generation (Scatter/Scatter.h): one thread per cell around the
// viewer and type. Each cell holds a fixed set of candidates placed by hashes of the cell's
// coordinates; a candidate is kept by the density map, set on the ground with its normal, kept by
// its type's slope range, and written as a row of the GPU scene's transient stream (streamrecord)
// with its own cull distance, its tint from the ground's colour and its visibility from the ground's
// baked lighting. Native (README, Rules).
import bindless;
import ground;
import heightfield;
import streamrecord;

[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Scatter.cpp, Constants.
struct ScatterConstants
{
    float4 planes[6];
    float4 camera;            // xyz, w: the square root of the view's zoom
    int4 grid;                // x, y: the first cell along x and z; z: cells per side; w: types
    float4 params;            // x: the cell's side; y: the fade start; w: the ground colour's scale
    float4 colourPlacement;   // origin x, z; texels per unit along x, z
    float4 bakedPlacement;
    uint4 textures;           // x: the ground colour (sRGB view); y: the baked map; z: the sampler; w: channels
    uint4 stream;             // x: the instance table; y: the first row; z: the capacity; w: the count's buffer
    uint4 more;               // x: the count's offset; y: the statistics buffer; z: the height table
};
static const uint kConstantsBytes = 224;

// Scatter.cpp, GpuType.
struct ScatterType
{
    uint4 ids;     // x: mesh; y: variant; z: the density map; w: candidates per cell
    float4 layer;  // the density map's origin x, z; texels per unit along x, z
    float4 shape;  // x: the keep probability at density 1; y, z: the scale range; w: normal align
    float4 rules;  // x, y: the slope range; z: the ground tint; w: the radius at scale 1
    float4 range;  // x: the range, metres
};
static const uint kTypeBytes = 80;

struct Push
{
    uint constantsBuffer;
    uint constantsOffset;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

static const float kTwoPi = 6.28318530718;
static const uint kNoChannel = 0xFF;
// The fade band of each plant's cull (GpuScene.h, Cull), a share of its squared distance.
static const float kFadeBand = 0.1;

uint pcg(uint v)
{
    const uint state = v * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float unit(uint h)
{
    return float(h >> 8) * (1.0 / 16777216.0);
}

// A map's texel at world point `xz`, filtered; `absent` without the map or outside it.
float4 sampleMap(uint texture, uint sampler, float4 placement, float2 xz, float4 absent)
{
    if (texture == 0)
        return absent;
    uint w, h;
    g_textures2D[NonUniformResourceIndex(texture)].GetDimensions(w, h);
    const float2 texel = (xz - placement.xy) * placement.zw;
    if (any(texel < -0.5) || texel.x > float(w) - 0.5 || texel.y > float(h) - 0.5)
        return absent;
    const float2 uv = (texel + 0.5) / float2(w, h);
    return g_textures2D[NonUniformResourceIndex(texture)].SampleLevel(g_samplers[sampler], uv, 0.0);
}

float channel(float4 texel, uint c)
{
    return c == kNoChannel ? 1.0 : c == 0 ? texel.r : c == 1 ? texel.g : c == 2 ? texel.b : texel.a;
}

bool inFrustum(ScatterConstants c, float3 centre, float radius)
{
    for (uint i = 0; i < 6; ++i)
        if (dot(c.planes[i].xyz, centre) + c.planes[i].w < -radius)
            return false;
    return true;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csMain(uint3 id: SV_DispatchThreadID)
{
    const ScatterConstants c = g_buffers[push.constantsBuffer].Load<ScatterConstants>(push.constantsOffset);
    const uint side = uint(c.grid.z);
    if (id.x >= side * side || id.y >= uint(c.grid.w))
        return;
    const ScatterType t = g_buffers[push.constantsBuffer].Load<ScatterType>(push.constantsOffset + kConstantsBytes + id.y * kTypeBytes);
    const int2 cell = c.grid.xy + int2(int(id.x % side), int(id.x / side));
    const float size = c.params.x;
    const float2 low = float2(cell) * size;
    const float range = t.range.x;
    const float reach = range * c.camera.w;
    const float2 outside = max(max(low - c.camera.xz, c.camera.xz - (low + size)), 0.0);
    if (dot(outside, outside) > reach * reach)
        return;

    const uint table = c.more.z;
    const uint sampler = c.textures.z;
    const uint seed = pcg(uint(cell.x) * 73856093u ^ pcg(uint(cell.y) * 19349663u ^ (id.y * 83492791u)));
    for (uint k = 0; k < t.ids.w; ++k)
    {
        const uint h0 = pcg(seed + k * 0x9E3779B9u);
        const uint h1 = pcg(h0);
        const uint h2 = pcg(h1);
        const uint h3 = pcg(h2);
        const uint h4 = pcg(h3);
        const uint h5 = pcg(h4);
        const float2 xz = low + float2(unit(h0), unit(h1)) * size;
        const float flat = distance(xz, c.camera.xz);
        // The plant's own distance, between the fade start and the range (decision 14).
        const float drawDistance = range * lerp(c.params.y, 1.0, unit(h2));
        if (flat > drawDistance * c.camera.w)
            continue;
        const float density = sampleMap(t.ids.z, sampler, t.layer, xz, float4(0.0, 0.0, 0.0, 0.0)).r;
        if (unit(h3) >= density * t.shape.x)
            continue;
        int region;
        const float height = groundHeight(table, xz, region);
        if (region < 0)
            continue;
        const float3 normal = regionNormal(loadHeightRegion(table, uint(region)), xz, sampler);
        if (normal.y < t.rules.x || normal.y > t.rules.y)
            continue;
        const float scale = lerp(t.shape.y, t.shape.z, unit(h4));
        const float radius = t.rules.w * scale;
        const float3 root = float3(xz.x, height, xz.y);
        // Beyond the unzoomed range only what the view sees.
        if (flat > range && !inFrustum(c, root, radius))
            continue;

        const float angle = unit(h5) * kTwoPi;
        const float3 up = normalize(lerp(float3(0.0, 1.0, 0.0), normal, t.shape.w));
        const float3 heading = float3(cos(angle), 0.0, sin(angle));
        const float3 x = normalize(heading - up * dot(heading, up));
        const float3 z = cross(x, up);
        float4 transform[3];
        transform[0] = float4(x.x * scale, up.x * scale, z.x * scale, root.x);
        transform[1] = float4(x.y * scale, up.y * scale, z.y * scale, root.y);
        transform[2] = float4(x.z * scale, up.z * scale, z.z * scale, root.z);

        uint row;
        g_rw[c.stream.w].InterlockedAdd(c.more.x, 1u, row);
        if (row >= c.stream.z)
        {
            g_rw[c.more.y].InterlockedAdd(4, 1u);
            continue;
        }
        g_rw[c.more.y].InterlockedAdd(0, 1u);

        StreamInstance r = streamInstance(t.ids.x, t.ids.y, transform, transform,
                                          float4(radius, radius / drawDistance, 0.0, kFadeBand));
        const float4 baked = sampleMap(c.textures.y, sampler, c.bakedPlacement, xz, float4(1.0, 1.0, 1.0, 1.0));
        r.sunVisibility = channel(baked, c.textures.w & 0xFF);
        r.skyVisibility = channel(baked, (c.textures.w >> 8) & 0xFF);
        const float4 ground = sampleMap(c.textures.x, sampler, c.colourPlacement, xz, float4(0.0, 0.0, 0.0, -1.0));
        r.tint = ground.a < 0.0 ? float3(1.0, 1.0, 1.0) : lerp(float3(1.0, 1.0, 1.0), ground.rgb * c.params.w, t.rules.z);
        storeStreamInstance(g_rw[c.stream.x], c.stream.y + row, r);
    }
}
