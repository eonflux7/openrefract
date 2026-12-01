// rend-rewrite M3.5, M3.6: the standard surface (Material/Standard.h) in the scene pass: a part of a
// GPU scene instance (GpuScene/GpuScene.h) drawn with a standard-surface material, lit by the frame's
// light and the instance's baked inputs. Its pipelines are the material system's (GpuScene.cpp,
// prepare). Native (README, Rules).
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
    nointerpolation uint draw : DRAW;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : UV0;
    float2 detailUv : UV1;
    float2 bakedUv : UV2;
};

[shader("vertex")]
VsOut vsMain(uint vertex : SV_VulkanVertexID, uint draw : SV_VulkanInstanceID)
{
    const MeshDraw d = loadMeshDraw(push, draw);
    const MeshGeometry g = loadMeshGeometry(push, d.mesh);
    const MeshTransform t = loadMeshTransform(push, d.instance);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const StandardSurface m = loadStandard(push.materialBuffer, d.material);
    const uint2 sets = standardTexcoordSets(m);
    const MeshVertex v = meshVertex(push, d, g, t, vertex);

    VsOut o;
    o.draw = draw;
    o.position = worldToClip(f, v.world);
    o.world = v.world;
    o.normal = v.normal;
    o.tangent = v.tangent;
    o.uv = meshMaterialTexcoord(push, d, g, sets.x, standardAnimationSet(m), vertex);
    o.detailUv = meshTexcoord(g, sets.y, vertex);
    o.bakedUv = meshBakedUv(d, g, vertex);
    return o;
}

// The lit colour at `i`; `clip` discards the points the dither or the alpha test leave out (no
// discard after the cut-out prepass, whose depth already left them out).
float4 shadeStandard(VsOut i, bool front, bool clip)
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
    p.uv = i.uv;
    p.detailUv = i.detailUv;
    const SurfaceInputs s = evaluateStandard(loadStandard(push.materialBuffer, d.material), p);
    if (clip && s.clipped)
        discard;
    const MeshBaked b = meshBaked(f, d, meshHasBaked(d, g), i.bakedUv);
    return meshShade(f, d, s, i.world, b);
}

[shader("fragment")]
float4 psMain(VsOut i, bool front : SV_IsFrontFace) : SV_Target0
{
    return shadeStandard(i, front, true);
}

// The cut-out prepass (Scene.h, kCutoutDepthPass): depth only, with the dither and the alpha test.
[shader("fragment")]
void psDepth(VsOut i)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    if (meshDithered(d, i.position) || standardClipped(loadStandard(push.materialBuffer, d.material), i.uv))
        discard;
}

// The shading after the prepass (Scene.h, kCutoutShadePass): depth tested equal, nothing discarded.
[shader("fragment")]
float4 psShade(VsOut i, bool front : SV_IsFrontFace) : SV_Target0
{
    return shadeStandard(i, front, false);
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
    p.uv = i.uv;
    p.detailUv = i.detailUv;
    const SurfaceInputs s = evaluateStandard(loadStandard(push.materialBuffer, d.material), p);
    if (s.clipped)
        discard;
    return meshBake(s, i.position.z);
}
