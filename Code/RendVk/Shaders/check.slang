// rend-rewrite M1.2: the pass check's shaders (Gfx/Check.cpp). Run once when the device is created:
// quads from a vertex buffer with a D3DCOLOR attribute, drawn in solid colour through a stencil
// mask and with alpha blending, and one that samples a render target through the bindless table.
// M2.4: the pool check's quads, pulled from the geometry pool with one vertex element of each type.
// M4.2: the storage check's dispatch. Nothing here is drawn on screen.
import bindless;

// Gfx/Check.cpp, CheckPush.
struct Push
{
    float4 colour;  // multiplies the vertex colour
    uint texture;   // table indices, psTextured only
    uint sampler;
    uint pad0;
    uint pad1;
    uint poolBuffer;  // the pool check's vertices: table index, byte offset, stride
    uint poolOffset;
    uint poolStride;
    uint pad2;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct VsIn
{
    [[vk::location(0)]] float2 position : POSITION;
    [[vk::location(1)]] float4 colour : COLOR;
};

struct VsOut
{
    float4 position : SV_Position;
    float4 colour : COLOR0;
    float2 uv : TEXCOORD0;
};

// Positions are in normalised device coordinates, y -1 at the top; the texture coordinate maps
// the render area onto the whole texture, row 0 at the top.
[shader("vertex")]
VsOut vsMain(VsIn v)
{
    VsOut o;
    o.position = float4(v.position, 0.5, 1.0);
    o.colour = v.colour;
    o.uv = v.position * 0.5 + 0.5;
    return o;
}

[shader("fragment")]
float4 psSolid(VsOut i) : SV_Target0
{
    return i.colour * push.colour;
}

[shader("fragment")]
float4 psTextured(VsOut i) : SV_Target0
{
    return g_textures2D[push.texture].Sample(g_samplers[push.sampler], i.uv) * i.colour * push.colour;
}

struct PulledOut
{
    float4 position : SV_Position;
    nointerpolation float4 value : TEXCOORD0;
};

// A pool check vertex: a float2 position at byte 0, an element type at byte 8 and an element of
// that type at byte 12. Its four vertices share the type and the element.
[shader("vertex")]
PulledOut vsPulled(uint id : SV_VulkanVertexID)
{
    VertexStream s;
    s.buffer = push.poolBuffer;
    s.offset = push.poolOffset;
    s.stride = push.poolStride;
    PulledOut o;
    o.position = float4(loadFloat2(s.buffer, vertexAddress(s, id, 0)), 0.5, 1.0);
    const uint type = g_buffers[s.buffer].Load(vertexAddress(s, id, 8));
    o.value = loadElement(s.buffer, vertexAddress(s, id, 12), type);
    return o;
}

[shader("fragment")]
float4 psPulled(PulledOut i) : SV_Target0
{
    return i.value;
}

// The storage check (M4.2): each texel of mip 1 of the check texture is the texel of mip 0 at twice
// its coordinates, read through the sampled view, plus (1, 0.5); written through mip 1's storage
// index, `texture` the sampled index and `sampler` the storage index.
[shader("compute")]
[numthreads(4, 4, 1)]
void csStorage(uint3 id : SV_DispatchThreadID)
{
    const float2 below = g_textures2D[push.texture].Load(int3(id.xy * 2, 0)).xy;
    g_storage[push.sampler].Store(id.xy, float4(below + float2(1.0, 0.5), 0.0, 0.0));
}
