// rend-rewrite M1.2: the pass check's shaders (Gfx/Check.cpp). Run once when the device is created:
// quads from a vertex buffer with a D3DCOLOR attribute, drawn in solid colour through a stencil
// mask and with alpha blending, and one that samples a render target through the bindless table.
// Nothing here is drawn on screen.
import bindless;

// Gfx/Check.cpp, CheckPush.
struct Push
{
    float4 colour;  // multiplies the vertex colour
    uint texture;   // table indices, psTextured only
    uint sampler;
    uint pad0;
    uint pad1;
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
