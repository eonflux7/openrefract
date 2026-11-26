// rend-rewrite M0.5: the check pipeline. One triangle with red, green and blue corners, placed
// from the vertex index alone (no vertex buffer, no descriptors), drawn over the frame's clear.
// It shows that the shader pack is built, loaded and drawn from; the renderer's own pipelines
// replace it.

struct VsOut
{
    float4 position : SV_Position;
    float3 colour : COLOR0;
};

static const float2 kCorners[3] = { float2(0.0, -0.6), float2(0.55, 0.5), float2(-0.55, 0.5) };
static const float3 kColours[3] = { float3(1.0, 0.2, 0.2), float3(0.2, 1.0, 0.2), float3(0.2, 0.3, 1.0) };

// SV_VulkanVertexID is gl_VertexIndex as is. SV_VertexID would subtract the base vertex and need
// the shaderDrawParameters feature.
[shader("vertex")]
VsOut vsMain(uint id : SV_VulkanVertexID)
{
    VsOut o;
    o.position = float4(kCorners[id % 3], 0.0, 1.0);
    o.colour = kColours[id % 3];
    return o;
}

[shader("fragment")]
float4 psMain(VsOut i) : SV_Target0
{
    return float4(i.colour, 1.0);
}
