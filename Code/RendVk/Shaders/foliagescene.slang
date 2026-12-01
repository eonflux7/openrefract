// rend-rewrite M5.4: the foliage surface (Material/Foliage.h) in the scene pass: a part of a GPU
// scene instance (GpuScene/GpuScene.h) drawn with a foliage material, lit by the frame's light and
// the instance's baked inputs, as standardscene.slang draws the standard surface. A two-sided
// material's back faces shade with the normal reversed; the wind bends the vertices in meshVertex.
// Its pipelines are the material system's (GpuScene.cpp, prepare). Native (README, Rules).
import bindless;
import frame;
import material;
import foliage;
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
    float3 uv : UV0;  // z: the vertex's occlusion, beside the coordinates so every entry reads it
    float2 bakedUv : UV1;
    float4 previousClip : PREVIOUS;  // the motion vectors' (M6.4); unset in the cut-out prepass
};

// The vertex; with `motion`, also where it was the frame before.
VsOut vertexOut(uint vertex, uint draw, bool motion)
{
    const MeshDraw d = loadMeshDraw(push, draw);
    const MeshGeometry g = loadMeshGeometry(push, d.mesh);
    const MeshTransform t = loadMeshTransform(push, d.instance);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const FoliageSurface m = loadFoliage(push.materialBuffer, d.material);
    const MeshVertex v = meshVertex(push, d, g, t, vertex);

    VsOut o;
    o.draw = draw;
    o.position = worldToClip(f, v.world);
    o.world = v.world;
    o.normal = v.normal;
    o.tangent = v.tangent;
    o.uv = float3(meshTexcoord(g, foliageTexcoordSet(m), vertex), v.occlusion);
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
SceneOut shadeFoliage(VsOut i, bool front, bool clip, bool localLit)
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
    p.uv = i.uv.xy;
    p.detailUv = i.uv.xy;
    const SurfaceInputs s = evaluateFoliage(loadFoliage(push.materialBuffer, d.material), p, i.uv.z);
    if (clip && s.clipped)
        discard;
    const MeshBaked b = meshBaked(f, d, meshHasBaked(d, g), i.bakedUv);
    return sceneOut(meshShade(f, d, s, i.world, i.position.xy, b, localLit), sceneMotion(f, i.position, i.previousClip));
}

[shader("fragment")]
SceneOut psMain(VsOut i, bool front : SV_IsFrontFace)
{
    return shadeFoliage(i, front, true, true);
}

// Without the local lights (M6.7, Scene.h kUnlitPass): where no listed light reaches.
[shader("fragment")]
SceneOut psMainUnlit(VsOut i, bool front : SV_IsFrontFace)
{
    return shadeFoliage(i, front, true, false);
}

// The cut-out prepass (Scene.h, kCutoutDepthPass) and, since M6.5, the depth views (kDepthViewPass):
// depth only, with the dither and the alpha test.
[shader("fragment")]
void psDepth(VsOut i)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    if (meshDithered(push, d, i.position) || foliageClipped(loadFoliage(push.materialBuffer, d.material), i.uv.xy))
        discard;
}

// The shading after the prepass (Scene.h, kCutoutShadePass): depth tested equal, nothing discarded.
[shader("fragment")]
SceneOut psShade(VsOut i, bool front : SV_IsFrontFace)
{
    return shadeFoliage(i, front, false, true);
}

// Likewise without the local lights (Scene.h kCutoutShadeUnlitPass).
[shader("fragment")]
SceneOut psShadeUnlit(VsOut i, bool front : SV_IsFrontFace)
{
    return shadeFoliage(i, front, false, false);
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
    p.uv = i.uv.xy;
    p.detailUv = i.uv.xy;
    const SurfaceInputs s = evaluateFoliage(loadFoliage(push.materialBuffer, d.material), p, i.uv.z);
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
    if (foliageClipped(loadFoliage(push.materialBuffer, d.material), i.uv.xy))
        discard;
}
