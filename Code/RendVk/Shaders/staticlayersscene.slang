// rend-rewrite M3.5: the retail static layers (Import/StaticLayersBlock.h) in the scene pass, as
// standardscene.slang draws the standard surface: the same records and lighting (meshscene.slang),
// the block's four texture coordinate sets. Registered by the retail import layer
// (Import/StaticMesh.cpp).
import bindless;
import frame;
import material;
import lighting;
import meshscene;
import staticlayers;

[[vk::push_constant]] ConstantBuffer<MeshPush> push;

struct VsOut
{
    float4 position : SV_Position;
    nointerpolation uint draw : DRAW;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 base : UV0;
    float2 detail : UV1;
    float2 dirt : UV2;
    float2 crack : UV3;
    float2 bakedUv : UV4;
};

[shader("vertex")]
VsOut vsMain(uint vertex : SV_VulkanVertexID, uint draw : SV_VulkanInstanceID)
{
    const MeshDraw d = loadMeshDraw(push, draw);
    const MeshGeometry g = loadMeshGeometry(push, d.mesh);
    const MeshTransform t = loadMeshTransform(push, d.instance);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const StaticLayers m = loadStaticLayers(push.materialBuffer, d.material);
    const MeshVertex v = meshVertex(push, d, g, t, vertex);

    VsOut o;
    o.draw = draw;
    o.position = worldToClip(f, v.world);
    o.world = v.world;
    o.normal = v.normal;
    o.tangent = v.tangent;
    o.base = meshTexcoord(g, m.sets.x, vertex);
    o.detail = meshTexcoord(g, m.sets.y, vertex);
    o.dirt = meshTexcoord(g, m.sets.z, vertex);
    o.crack = meshTexcoord(g, m.sets.w, vertex);
    o.bakedUv = meshBakedUv(d, g, vertex);
    return o;
}

// The lit colour at `i`; `clip` discards the points the dither or the alpha test leave out (no
// discard after the cut-out prepass, whose depth already left them out).
float4 shadeStaticLayers(VsOut i, bool front, bool clip)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    if (clip && meshDithered(d, i.position))
        discard;
    const MeshGeometry g = loadMeshGeometry(push, d.mesh);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    SurfacePoint p;
    p.position = i.world;
    p.normal = normalize(front ? i.normal : -i.normal);
    p.backFace = !front;
    p.tangent = meshTangent(i.tangent);
    p.uv = i.base;
    p.detailUv = i.detail;
    StaticLayersUv uv;
    uv.base = i.base;
    uv.detail = i.detail;
    uv.dirt = i.dirt;
    uv.crack = i.crack;
    const SurfaceInputs s = evaluateStaticLayers(loadStaticLayers(push.materialBuffer, d.material), p, uv);
    if (clip && s.clipped)
        discard;
    const MeshBaked b = meshBaked(f, d, meshHasBaked(d, g), i.bakedUv);
    return meshShade(f, d, s, i.world, b);
}

[shader("fragment")]
float4 psMain(VsOut i, bool front : SV_IsFrontFace) : SV_Target0
{
    return shadeStaticLayers(i, front, true);
}

// The cut-out prepass (Scene.h, kCutoutDepthPass): depth only, with the dither and the alpha test.
[shader("fragment")]
void psDepth(VsOut i)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    if (meshDithered(d, i.position) || staticLayersClipped(loadStaticLayers(push.materialBuffer, d.material), i.base))
        discard;
}

// The shading after the prepass (Scene.h, kCutoutShadePass): depth tested equal, nothing discarded.
[shader("fragment")]
float4 psShade(VsOut i, bool front : SV_IsFrontFace) : SV_Target0
{
    return shadeStaticLayers(i, front, false);
}

// The impostors' bake (Impostor/Impostor.h, kBakePass): the surface unlit, with the alpha test.
[shader("fragment")]
MeshBakeOut psBake(VsOut i, bool front : SV_IsFrontFace)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    SurfacePoint p;
    p.position = i.world;
    p.normal = normalize(front ? i.normal : -i.normal);
    p.backFace = !front;
    p.tangent = meshTangent(i.tangent);
    p.uv = i.base;
    p.detailUv = i.detail;
    StaticLayersUv uv;
    uv.base = i.base;
    uv.detail = i.detail;
    uv.dirt = i.dirt;
    uv.crack = i.crack;
    const SurfaceInputs s = evaluateStaticLayers(loadStaticLayers(push.materialBuffer, d.material), p, uv);
    if (s.clipped)
        discard;
    return meshBake(s, i.position.z);
}
