// rend-rewrite M3.10: the terrain surface's check (Material/TerrainCheck.cpp). Run once when the
// material system is first prepared: a full-screen triangle drawn into three float targets, one
// column per case, each column evaluating one terrain-surface instance from the material buffer at
// the point and with the tile its push constants give, and writing its inputs raw. Nothing here is
// drawn on screen.
import bindless;
import material;
import terrainsurface;

// Material/TerrainCheck.cpp, Push.
struct Push
{
    uint4 header;     // x: the material buffer, y: the instance's address
    TerrainTile tile;
    float4 position;  // xyz; w: the view distance
    float4 normal;    // xyz, unit length
    float4 tileUv;    // xy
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
    float4 surface : SV_Target2;  // metalness, occlusion, clipped, 0
};

[shader("fragment")]
Out psMain(float4 position : SV_Position)
{
    TerrainPoint p;
    p.position = push.position.xyz;
    p.normal = push.normal.xyz;
    p.tileUv = push.tileUv.xy;
    p.viewDistance = push.position.w;
    const SurfaceInputs s = evaluateTerrain(push.header.x, push.header.y, push.tile, p);
    Out o;
    o.colour = float4(s.baseColour, s.alpha);
    o.normal = float4(s.normal, s.roughness);
    o.surface = float4(s.metalness, s.occlusion, s.clipped ? 1.0 : 0.0, 0.0);
    return o;
}
