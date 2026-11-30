// rend-rewrite M5.7: the ground overlay's writers drawn into a level from above (Overlay/Overlay.cpp,
// drawRect). Each piece's standard surface (Material/Standard.h) is evaluated as on a mesh facing up,
// its tangent frame from the screen derivatives (the pixel grid is world x and z). Two targets,
// blended "over" with premultiplied results: the base colour and the coverage; the normal's x and z
// (as n * 0.5 + 0.5) and the roughness. Native (README, Rules).
import bindless;
import material;
import standard;

#include "Overlay/Blocks.h"

// Overlay.cpp, WritePush.
struct WritePush
{
    uint meshTable;
    uint meshOffset;
    uint materialBuffer;
    uint materialAddress;
    float4 transform[3];  // world x, y, z = dot(float4(p, 1), transform[i])
    float4 mapping;       // clip x = world x * x + y; clip y = world z * z + w
};

[[vk::push_constant]] ConstantBuffer<WritePush> push;

struct VsOut
{
    float4 position : SV_Position;
    float2 worldXZ : WORLD;
    float4 uv : TEXCOORD0;  // xy the first set, zw the second
    float coverage : COVERAGE;
};

float4 attribute(OverlayMesh m, uint4 a, uint vertex)
{
    return loadElement(m.vertices.x, m.vertices.y + a.x + vertex * a.y, a.z);
}

[shader("vertex")]
VsOut vsWrite(uint vertex : SV_VulkanVertexID)
{
    const WritePush p = push;
    const OverlayMesh m = g_buffers[p.meshTable].Load<OverlayMesh>(p.meshOffset);
    const float3 local = attribute(m, m.position, vertex).xyz * m.scale.xyz;
    const float4 h = float4(local, 1.0);
    const float3 world = float3(dot(h, p.transform[0]), dot(h, p.transform[1]), dot(h, p.transform[2]));
    VsOut o;
    o.position = float4(world.x * p.mapping.x + p.mapping.y, world.z * p.mapping.z + p.mapping.w, 0.0, 1.0);
    o.worldXZ = world.xz;
    const float2 uv0 = m.texcoord0.z != kElementUnused ? attribute(m, m.texcoord0, vertex).xy * m.scale.w : float2(0.0, 0.0);
    const float2 uv1 = m.texcoord1.z != kElementUnused ? attribute(m, m.texcoord1, vertex).xy * m.scale.w : uv0;
    o.uv = float4(uv0, uv1);
    o.coverage = m.coverage.z != kElementUnused ? saturate(attribute(m, m.coverage, vertex).x) : 1.0;
    return o;
}

struct PsOut
{
    float4 colour : SV_Target0;
    float4 material : SV_Target1;
};

[shader("fragment")]
PsOut psWrite(VsOut i)
{
    const WritePush p = push;
    const StandardSurface m = loadStandard(p.materialBuffer, p.materialAddress);
    const uint2 sets = standardTexcoordSets(m);
    SurfacePoint sp;
    sp.position = float3(i.worldXZ.x, 0.0, i.worldXZ.y);
    sp.normal = float3(0.0, 1.0, 0.0);
    sp.backFace = false;
    sp.tangent = float4(0.0, 0.0, 0.0, 0.0);  // from the derivatives
    sp.uv = sets.x == 1 ? i.uv.zw : i.uv.xy;
    sp.detailUv = sets.y == 1 ? i.uv.zw : i.uv.xy;
    const SurfaceInputs s = evaluateStandard(m, sp);
    const float coverage = s.clipped ? 0.0 : saturate(s.alpha * i.coverage);

    PsOut o;
    // Blended srcAlpha / invSrcAlpha for colour, one / invSrcAlpha for alpha: premultiplied results.
    o.colour = float4(s.baseColour, coverage);
    o.material = float4(saturate(s.normal.xz * 0.5 + 0.5), saturate(s.roughness), coverage);
    return o;
}
