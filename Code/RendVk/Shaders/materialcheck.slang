// rend-rewrite M3.3, M5.4: the material check's shaders (Material/Check.cpp). Run once when the
// material system is first prepared: a full-screen triangle drawn into float targets, one column per
// case, each column evaluating one standard-surface (psMain, three targets) or foliage-surface
// (psFoliage, four targets) instance from the material buffer and writing its inputs raw. Nothing
// here is drawn on screen.
import bindless;
import material;
import standard;
import foliage;

// Material/Check.cpp, Push.
struct Push
{
    uint materialBuffer;
    uint address;
    uint tangentSign;  // the case's tangent: 0 none (derivative frame), 1 positive, 2 negative
    uint backFace;     // psFoliage: the plane seen from below, its normal reversed
    float vertexOcclusion;  // psFoliage
    uint pad0;
    uint pad1;
    uint pad2;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

[shader("vertex")]
float4 vsMain(uint vertex : SV_VulkanVertexID) : SV_Position
{
    const float2 p = float2(vertex == 1 ? 3.0 : -1.0, vertex == 2 ? 3.0 : -1.0);
    return float4(p, 0.5, 1.0);
}

struct Out
{
    float4 colour : SV_Target0;   // base colour, alpha
    float4 normal : SV_Target1;   // normal, roughness
    float4 surface : SV_Target2;  // metalness, occlusion, clipped, the texture coordinate sets
};

[shader("fragment")]
Out psMain(float4 position : SV_Position)
{
    const StandardSurface m = loadStandard(push.materialBuffer, push.address);
    // A plane facing +y whose u grows along +x and v along +z, from the pixel position, so the
    // derivative frame is known: tangent +x, bitangent +z.
    SurfacePoint p;
    p.position = float3(position.x, 0.0, position.y) * 0.01;
    p.normal = float3(0.0, 1.0, 0.0);
    p.backFace = false;
    p.uv = float2(position.x * 0.1, position.y * 0.2);
    p.detailUv = p.uv * 3.0;
    const float sign = push.tangentSign == 1 ? 1.0 : push.tangentSign == 2 ? -1.0 : 0.0;
    p.tangent = float4(1.0, 0.0, 0.0, sign);

    const SurfaceInputs s = evaluateStandard(m, p);
    const uint2 sets = standardTexcoordSets(m);
    Out o;
    o.colour = float4(s.baseColour, s.alpha);
    o.normal = float4(s.normal, s.roughness);
    o.surface = float4(s.metalness, s.occlusion, s.clipped ? 1.0 : 0.0, float(sets.x + sets.y * 16));
    return o;
}

struct FoliageOut
{
    float4 colour : SV_Target0;        // reflected base colour, alpha
    float4 normal : SV_Target1;        // normal, roughness
    float4 transmission : SV_Target2;  // transmission, occlusion
    float4 flags : SV_Target3;         // clipped, metalness, the texture coordinate set
};

// The foliage surface on the same plane as psMain's, from above or, for a back face, from below
// with the normal reversed as the scene entries reverse it.
[shader("fragment")]
FoliageOut psFoliage(float4 position : SV_Position)
{
    const FoliageSurface m = loadFoliage(push.materialBuffer, push.address);
    SurfacePoint p;
    p.position = float3(position.x, 0.0, position.y) * 0.01;
    p.normal = push.backFace != 0 ? float3(0.0, -1.0, 0.0) : float3(0.0, 1.0, 0.0);
    p.backFace = push.backFace != 0;
    p.uv = float2(position.x * 0.1, position.y * 0.2);
    p.detailUv = p.uv;
    const float sign = push.tangentSign == 1 ? 1.0 : push.tangentSign == 2 ? -1.0 : 0.0;
    p.tangent = float4(1.0, 0.0, 0.0, sign);

    const SurfaceInputs s = evaluateFoliage(m, p, push.vertexOcclusion);
    FoliageOut o;
    o.colour = float4(s.baseColour, s.alpha);
    o.normal = float4(s.normal, s.roughness);
    o.transmission = float4(s.transmission, s.occlusion);
    o.flags = float4(s.clipped ? 1.0 : 0.0, s.metalness, float(foliageTexcoordSet(m)), 0.0);
    return o;
}
