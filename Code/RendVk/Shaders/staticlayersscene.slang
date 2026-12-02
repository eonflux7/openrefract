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
    float4 previousClip : PREVIOUS;  // the motion vectors' (M6.4); unset in the cut-out prepass
};

// The vertex; with `motion`, also where it was the frame before.
VsOut vertexOut(uint vertex, uint draw, bool motion)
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
    o.previousClip = motion ? meshPreviousClip(push, d, g, vertex) : float4(0.0, 0.0, 0.0, 1.0);
    return o;
}

[shader("vertex")]
VsOut vsMain(uint vertex : SV_VulkanVertexID, uint draw : SV_VulkanInstanceID)
{
    return vertexOut(vertex, draw, true);
}

// The cut-out prepass's vertex stage, without the motion.
[shader("vertex")]
VsOut vsDepth(uint vertex : SV_VulkanVertexID, uint draw : SV_VulkanInstanceID)
{
    return vertexOut(vertex, draw, false);
}

// The lit colour at `i`; `clip` discards the points the dither or the alpha test leave out (no
// discard after the cut-out prepass, whose depth already left them out).
SceneOut shadeStaticLayers(VsOut i, bool front, bool clip, bool localLit)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    if (clip && meshDithered(push, d, i.position))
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
    return sceneOut(meshShade(f, d, s, i.world, i.position.xy, b, localLit), sceneMotion(f, i.position, i.previousClip));
}

[shader("fragment")]
SceneOut psMain(VsOut i, bool front : SV_IsFrontFace)
{
    return shadeStaticLayers(i, front, true, true);
}

// Without the local lights (M6.7, Scene.h kUnlitPass): where no listed light reaches.
[shader("fragment")]
SceneOut psMainUnlit(VsOut i, bool front : SV_IsFrontFace)
{
    return shadeStaticLayers(i, front, true, false);
}

// The cut-out prepass (Scene.h, kCutoutDepthPass) and, since M6.5, the depth views (kDepthViewPass):
// depth only, with the dither and the alpha test.
[shader("fragment")]
void psDepth(VsOut i)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    if (meshDithered(push, d, i.position) || staticLayersClipped(loadStaticLayers(push.materialBuffer, d.material), i.base, i.detail))
        discard;
}

// The shading after the prepass (Scene.h, kCutoutShadePass): depth tested equal, nothing discarded.
[shader("fragment")]
SceneOut psShade(VsOut i, bool front : SV_IsFrontFace)
{
    return shadeStaticLayers(i, front, false, true);
}

// Likewise without the local lights (Scene.h kCutoutShadeUnlitPass).
[shader("fragment")]
SceneOut psShadeUnlit(VsOut i, bool front : SV_IsFrontFace)
{
    return shadeStaticLayers(i, front, false, false);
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

// The local views (M6.7, Scene.h kLocalDepthPass): the vertex placed in its face's slot of a light's
// atlas (meshscene.slang, meshLocalClip), depth only with the alpha test and no dither.
[shader("vertex")]
VsOut vsLocal(uint vertex : SV_VulkanVertexID, uint draw : SV_VulkanInstanceID, out float clip[4] : SV_ClipDistance)
{
    VsOut o = vertexOut(vertex, draw, false);
    float4 distances;
    o.position = meshLocalClip(push, draw, o.world, distances);
    clip[0] = distances.x;
    clip[1] = distances.y;
    clip[2] = distances.z;
    clip[3] = distances.w;
    return o;
}

[shader("fragment")]
void psLocal(VsOut i)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    if (staticLayersClipped(loadStaticLayers(push.materialBuffer, d.material), i.base, i.detail))
        discard;
}
