// rend-rewrite M3.4: the material spheres (Scene/Spheres.cpp, BF2_REND_VK_SPHERES): standard-surface
// instances on generated spheres in front of the camera, lit by the frame's light, to look at the
// shading in the game.
import bindless;
import frame;
import material;
import standard;
import lighting;

// Spheres.cpp, Push.
struct Push
{
    uint frameBuffer;
    uint frameOffset;
    uint materialBuffer;
    uint tableBuffer;
    uint tableOffset;
    uint pad0;
    uint pad1;
    uint pad2;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

// Spheres.cpp, Sphere.
struct Sphere
{
    float4 centre;   // xyz; w: radius
    uint4 material;  // x: the instance's row address
};

static const uint kSegments = 48;  // around
static const uint kRings = 24;     // pole to pole
static const float kPi = 3.14159265358979;

struct VsOut
{
    float4 position : SV_Position;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : UV;
    nointerpolation uint material : MATERIAL;
};

[shader("vertex")]
VsOut vsMain(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    const Sphere sphere = g_buffers[push.tableBuffer].Load<Sphere>(push.tableOffset + instance * 32);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const uint quad = vertex / 6;
    const uint2 corners[6] = { uint2(0, 0), uint2(1, 0), uint2(1, 1), uint2(0, 0), uint2(1, 1), uint2(0, 1) };
    const uint2 c = uint2(quad % kSegments, quad / kSegments) + corners[vertex % 6];
    const float2 uv = float2(c) / float2(kSegments, kRings);
    const float theta = uv.y * kPi;
    const float phi = uv.x * 2.0 * kPi;
    const float3 n = float3(sin(theta) * cos(phi), cos(theta), sin(theta) * sin(phi));
    const float3 t = float3(-sin(phi), 0.0, cos(phi));
    const float3 b = float3(cos(theta) * cos(phi), -sin(theta), cos(theta) * sin(phi));

    VsOut o;
    o.world = sphere.centre.xyz + n * sphere.centre.w;
    o.position = worldToClip(f, o.world);
    o.normal = n;
    o.tangent = float4(t, dot(cross(n, t), b) >= 0.0 ? 1.0 : -1.0);
    o.uv = uv * float2(4.0, 2.0);
    o.material = sphere.material.x;
    return o;
}

[shader("fragment")]
SceneOut psMain(VsOut i)
{
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    SurfacePoint p;
    p.position = i.world;
    p.normal = normalize(i.normal);
    p.backFace = false;
    p.tangent = i.tangent;
    p.uv = i.uv;
    p.detailUv = i.uv;
    const SurfaceInputs s = evaluateStandard(loadStandard(push.materialBuffer, i.material), p);
    LightInputs li;
    li.shadow = 1.0;
    li.irradiance = float3(0.0, 0.0, 0.0);
    return sceneOut(float4(shade(f.light, s, i.world, f.cameraPosition.xyz, li), 1.0),
                    sceneMotion(f, i.position, worldToPreviousClip(f, i.world)));
}
