// rend-rewrite M5.11: the water surface (Water/Water.h) in the water pass: the GPU scene's water bins
// (a part of an instance whose material is a water surface, GpuScene.h, Bucket::water) and the sea,
// a plane at a height out to the view's range that the pass draws itself. Each is shaded over the
// scene with dual-source blending (Scene.h, kWaterPass: the colour plus the scene times the
// transmittance) and then drawn into the depth alone (kWaterDepthPass). A surface the camera is below
// is not drawn: its vertices are moved outside the view. Native (README, Rules).
import bindless;
import frame;
import material;
import lighting;
import meshscene;
import water;

[[vk::push_constant]] ConstantBuffer<MeshPush> push;

// Water.cpp, SeaPush: the sea's draws.
struct SeaPush
{
    uint frameBuffer;
    uint frameOffset;
    uint materialBuffer;
    uint material;  // the sea's surface, its row address
    float height;
    uint segments;  // the plane's fan around the camera
    uint pad0;
    uint pad1;
};
[[vk::push_constant]] ConstantBuffer<SeaPush> seaPush;

// The water pass's two outputs: the first added to the scene, which is first multiplied by the second.
struct WaterTargets
{
    [[vk::location(0)]] [[vk::index(0)]] float4 colour : SV_Target0;
    [[vk::location(0)]] [[vk::index(1)]] float4 transmittance : SV_Target1;
};

// A point outside every view, for a surface that is not drawn.
static const float4 kHidden = float4(2.0, 2.0, 2.0, 1.0);

struct VsOut
{
    float4 position : SV_Position;
    nointerpolation uint draw : DRAW;
    float3 world : WORLD;
    float2 bakedUv : UV2;
};

[shader("vertex")]
VsOut vsMain(uint vertex : SV_VulkanVertexID, uint draw : SV_VulkanInstanceID)
{
    const MeshDraw d = loadMeshDraw(push, draw);
    const MeshGeometry g = loadMeshGeometry(push, d.mesh);
    const MeshTransform t = loadMeshTransform(push, d.instance);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const MeshVertex v = meshVertex(push, d, g, t, vertex);

    VsOut o;
    o.draw = draw;
    o.position = waterSeenFromBelow(f, v.world.y) ? kHidden : worldToClip(f, v.world);
    o.world = v.world;
    o.bakedUv = meshBakedUv(d, g, vertex);
    return o;
}

[shader("fragment")]
WaterTargets psMain(VsOut i)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    const MeshGeometry g = loadMeshGeometry(push, d.mesh);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const WaterSurface m = loadWaterSurface(push.materialBuffer, d.material);
    // The sun's visibility: the instance's baked shadow where it has one, else the ground's map.
    const bool baked = meshHasBaked(d, g);
    float sun = baked ? meshBaked(f, d, true, i.bakedUv).shadow : waterGroundSunVisibility(f, i.world);
    sun *= d.sunVisibility;
    const WaterShade s = shadeWater(f, m, i.world, i.position.xy, sun);
    WaterTargets o;
    o.colour = float4(s.radiance, 0.0);
    o.transmittance = float4(s.transmittance, 1.0);
    return o;
}

// The sea: a fan of triangles around the point under the camera, out past the view's range.
struct SeaOut
{
    float4 position : SV_Position;
    float3 world : WORLD;
};

[shader("vertex")]
SeaOut vsSea(uint vertex : SV_VertexID)
{
    const FrameConstants f = loadFrame(seaPush.frameBuffer, seaPush.frameOffset);
    const uint triangle = vertex / 3;
    const uint corner = vertex % 3;
    const float range = f.depth.z > 0.0 ? f.depth.z : f.depth.y;
    // The fan's polygon holds the circle of the range.
    const float segments = float(max(seaPush.segments, 3u));
    const float radius = range / cos(3.14159265 / segments);
    float3 world = float3(f.cameraPosition.x, seaPush.height, f.cameraPosition.z);
    if (corner != 0)
    {
        const float angle = 6.28318531 * float(triangle + corner - 1) / segments;
        world.x += radius * cos(angle);
        world.z += radius * sin(angle);
    }
    SeaOut o;
    o.position = waterSeenFromBelow(f, seaPush.height) ? kHidden : worldToClip(f, world);
    o.world = world;
    return o;
}

[shader("fragment")]
WaterTargets psSea(SeaOut i)
{
    const FrameConstants f = loadFrame(seaPush.frameBuffer, seaPush.frameOffset);
    const WaterSurface m = loadWaterSurface(seaPush.materialBuffer, seaPush.material);
    const WaterShade s = shadeWater(f, m, i.world, i.position.xy, waterGroundSunVisibility(f, i.world));
    WaterTargets o;
    o.colour = float4(s.radiance, 0.0);
    o.transmittance = float4(s.transmittance, 1.0);
    return o;
}
