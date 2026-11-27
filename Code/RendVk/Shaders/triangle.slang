// rend-rewrite M0.5 to M0.7: the check pipeline. One triangle with red, green and blue corners,
// drawn over the frame's clear and turning one degree per frame. Its vertices come from a gpu
// buffer filled by a staging upload, its checkerboard texture and sampler from the bindless table,
// and its rotation from per-frame constants in transient memory, read through a pointer. It shows
// that the shader pack, uploads, the table and transient memory work; the renderer's own pipelines
// replace it.
import bindless;

struct Vertex
{
    float4 position;
    float4 colour;
};

struct Frame
{
    float2 rotation;  // cos, sin
    float2 pad;
    float4 tint;
};

// Gfx/Device.cpp, CheckPush.
struct Push
{
    Frame* frame;
    uint vertexBuffer;
    uint texture;
    uint sampler;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct VsOut
{
    float4 position : SV_Position;
    float3 colour : COLOR0;
    float2 uv : TEXCOORD0;
};

// SV_VulkanVertexID is gl_VertexIndex as is. SV_VertexID would subtract the base vertex and need
// the shaderDrawParameters feature.
[shader("vertex")]
VsOut vsMain(uint id : SV_VulkanVertexID)
{
    Vertex v = g_buffers[push.vertexBuffer].Load<Vertex>(id * sizeof(Vertex));
    float2 r = push.frame->rotation;
    VsOut o;
    o.position = float4(v.position.x * r.x - v.position.y * r.y, v.position.x * r.y + v.position.y * r.x,
                        v.position.zw);
    o.colour = v.colour.rgb;
    o.uv = v.position.xy * 2.0 + 0.5;  // the checkerboard about twice across the triangle
    return o;
}

[shader("fragment")]
float4 psMain(VsOut i) : SV_Target0
{
    float3 texel = g_textures2D[push.texture].Sample(g_samplers[push.sampler], i.uv).rgb;
    return float4(i.colour * texel * push.frame->tint.rgb, 1.0);
}
