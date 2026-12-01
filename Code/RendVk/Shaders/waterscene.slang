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

// What the water's depth pass writes besides depth (M6.4): the surface's motion, which is the
// camera's (a water surface does not move), and its share in the scene's mask (Scene.h): the waves
// change under the surface and what is seen through it moves by its own depth, so the temporal
// resolve trusts the last frame less there. The locations are explicit: without a first target,
// Slang numbers the outputs from 0 whatever their SV_Target says, and the mask landed in the motion.
struct WaterDepthOut
{
    [[vk::location(1)]] float2 motion : SV_Target1;
    [[vk::location(2)]] float4 mask : SV_Target2;
};
static const float kWaterMask = 0.5;

WaterDepthOut waterDepthOut(FrameConstants f, float4 position, float3 world)
{
    WaterDepthOut o;
    o.motion = sceneMotion(f, position, worldToPreviousClip(f, world));
    o.mask = float4(kWaterMask, 0.0, 0.0, 0.0);
    return o;
}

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
    // Near the camera the sun's cascades (M6.6); the surface is flat and horizontal.
    sun = sunVisibility(f, i.world, float3(0.0, 1.0, 0.0), i.position.xy, sun);
    const WaterShade s = shadeWater(f, m, i.world, i.position.xy, sun);
    WaterTargets o;
    o.colour = float4(s.radiance, 0.0);
    o.transmittance = float4(s.transmittance, 1.0);
    return o;
}

// The water depth pass (Scene.h, kWaterDepthPass): the surface's place alone.
struct DepthOut
{
    float4 position : SV_Position;
    float3 world : WORLD;
};

[shader("vertex")]
DepthOut vsDepth(uint vertex : SV_VulkanVertexID, uint draw : SV_VulkanInstanceID)
{
    const VsOut v = vsMain(vertex, draw);
    DepthOut o;
    o.position = v.position;
    o.world = v.world;
    return o;
}

[shader("fragment")]
WaterDepthOut psDepth(DepthOut i)
{
    return waterDepthOut(loadFrame(push.frameBuffer, push.frameOffset), i.position, i.world);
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
    const float sun = sunVisibility(f, i.world, float3(0.0, 1.0, 0.0), i.position.xy, waterGroundSunVisibility(f, i.world));
    const WaterShade s = shadeWater(f, m, i.world, i.position.xy, sun);
    WaterTargets o;
    o.colour = float4(s.radiance, 0.0);
    o.transmittance = float4(s.transmittance, 1.0);
    return o;
}

// The sea's depth (Scene.h, kWaterDepthPass).
[shader("fragment")]
WaterDepthOut psSeaDepth(SeaOut i)
{
    return waterDepthOut(loadFrame(seaPush.frameBuffer, seaPush.frameOffset), i.position, i.world);
}
