// rend-rewrite M0.5, M0.6: the check pipeline. One triangle with red, green and blue corners,
// drawn over the frame's clear. Its vertices come from a gpu buffer filled by a staging upload and
// are read through the buffer's device address, passed as a push constant (no vertex input, no
// descriptors). It shows that the shader pack and the upload path work; the renderer's own
// pipelines replace it.

struct Vertex
{
    float4 position;
    float4 colour;
};

struct Push
{
    Vertex* vertices;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct VsOut
{
    float4 position : SV_Position;
    float3 colour : COLOR0;
};

// SV_VulkanVertexID is gl_VertexIndex as is. SV_VertexID would subtract the base vertex and need
// the shaderDrawParameters feature.
[shader("vertex")]
VsOut vsMain(uint id : SV_VulkanVertexID)
{
    Vertex v = push.vertices[id];
    VsOut o;
    o.position = v.position;
    o.colour = v.colour.rgb;
    return o;
}

[shader("fragment")]
float4 psMain(VsOut i) : SV_Target0
{
    return float4(i.colour, 1.0);
}
