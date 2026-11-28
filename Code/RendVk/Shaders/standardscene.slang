// rend-rewrite M3.5: the standard surface (Material/Standard.h) in the scene pass: a queued mesh
// (Queue/Queue.h) drawn with a standard-surface instance, lit by the frame's light and the draw's
// baked inputs. Its pipelines are the material system's (Queue.cpp, prepare). Native (README, Rules).
import bindless;
import frame;
import material;
import standard;
import lighting;
import meshscene;

[[vk::push_constant]] ConstantBuffer<MeshPush> push;

struct VsOut
{
    float4 position : SV_Position;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : UV0;
    float2 detailUv : UV1;
    float2 bakedUv : UV2;
};

[shader("vertex")]
VsOut vsMain(uint vertex : SV_VulkanVertexID)
{
    const MeshDraw d = loadMeshDraw(push);
    const MeshGeometry g = loadMeshGeometry(push, d.geometry);
    const MeshTransform t = loadMeshTransform(push, d.transform);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const uint2 sets = standardTexcoordSets(loadStandard(push.materialBuffer, d.material));
    const MeshVertex v = meshVertex(g, t, vertex);

    VsOut o;
    o.position = worldToClip(f, v.world);
    o.world = v.world;
    o.normal = v.normal;
    o.tangent = v.tangent;
    o.uv = meshTexcoord(g, sets.x, vertex);
    o.detailUv = meshTexcoord(g, sets.y, vertex);
    o.bakedUv = meshBakedUv(d, g, vertex);
    return o;
}

[shader("fragment")]
float4 psMain(VsOut i, bool front : SV_IsFrontFace) : SV_Target0
{
    const MeshDraw d = loadMeshDraw(push);
    const MeshGeometry g = loadMeshGeometry(push, d.geometry);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    SurfacePoint p;
    p.position = i.world;
    p.normal = normalize(front ? i.normal : -i.normal);
    p.tangent = meshTangent(i.tangent);
    p.uv = i.uv;
    p.detailUv = i.detailUv;
    const SurfaceInputs s = evaluateStandard(loadStandard(push.materialBuffer, d.material), p);
    if (s.clipped)
        discard;
    const MeshBaked b = meshBaked(f, d, meshHasBaked(d, g), i.bakedUv);
    return meshShade(f, d, s, i.world, b);
}
