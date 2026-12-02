// rend-rewrite M2.3, M3.4, M5.2: the 3D scene's frame constants (Scene/Scene.cpp, FrameConstants), imported by
// the shaders that draw into the scene. They live in the frame's transient memory and are read
// through the bindless table as a uniform buffer (since M6.11): a pass gets the uniform-buffer index
// (scene::frame()) in its push constants. Since M5.2 it holds the air hook too (air); since M5.4 the wind; since M5.8 the
// view's froxel grid and the decals the surfaces apply (decal.slang); since M5.9 what the particles
// draw with (particledraw.slang); since M5.11 what the water draws with (water.slang) and the air's
// form for it (airWater); since M6.4 what the motion vectors need (sceneMotion); since M6.6 the sun's
// cascades and the shadow function's entry (sunVisibility); since M6.7 the local lights (localLights);
// since M6.8 the fog, which air() and airWater() apply.
module frame;

import bindless;
import lighting;
import wind;
import froxel;
import shadow;
import material;
import locallight;
import fog;

#include "Decal/Blocks.h"
#include "Particle/Blocks.h"
#include "Water/Blocks.h"

public struct FrameConstants
{
    // Columns of the world-to-clip matrix, reverse-Z, with y already pointing down as Vulkan's clip
    // space has it: clip component j is dot(float4(world, 1), viewProjection[j]).
    public float4 viewProjection[4];
    public float4 worldToView[4];   // columns, likewise
    public float4 cameraPosition;   // world space; w is 1
    public float4 depth;            // near and far distance, the view's range (Scene.h, View)
    public float4 target;           // the scene target's width, height and their reciprocals

    // Motion (M6.4). The last frame's world-to-clip matrix as viewProjection holds it, without its
    // jitter (this frame's, for a view with no last frame); and xy: this frame's jitter, the offset
    // of viewProjection's image from the unjittered one in texture coordinates; z: the dither's
    // offset this frame (meshDithered), 0 unless temporal anti-aliasing is on.
    public float4 previousViewProjection[4];
    public float4 temporal;

    // The native light (M3.4, Light/Blocks.h): sun, exposure, environment.
    public LightFrame light;

    // The wind (M5.4, Wind/Blocks.h): this frame's, and the last frame's for motion.
    public WindState wind;
    public WindState previousWind;

    // The view's froxel grid (M5.8, Froxel/Blocks.h) and the decals binned into it (Decal/Blocks.h);
    // the overlay's frame has none.
    public FroxelGrid froxel;
    public DecalFrame decals;

    // The particles (M5.9, Particle/Blocks.h): their buffers, the scene's depth while it is read-only,
    // and the sun's visibility over the ground.
    public ParticleFrame particles;

    // The water (M5.11, Water/Blocks.h): the wave cascades, the scene's depth while the water reads
    // it in place, and the sun's visibility over the ground.
    public WaterFrame water;

    // The sun's cascades (M6.6, Shadow/Blocks.h); none in the depth views' and the bakes' frames.
    public ShadowFrame shadow;

    // The local lights (M6.7, Lights/Blocks.h), found through the scene camera's grid; none in the
    // depth views' and the bakes' frames.
    public LocalLightFrame localLights;

    // The fog and the range's end (M6.8, Fog/Blocks.h); none in the depth views' and the bakes'
    // frames.
    public FogFrame fog;
};

// The frame constants as uniform buffers (M6.11): the bindless table's binding 8 holds the transient
// blocks in 256-byte steps (Gfx/DeviceImpl.h, kBindingUniforms), in the storage buffers' layout.
// Read from a uniform buffer, the values stay in the GPU's constant banks instead of registers.
[[vk::binding(8, 0)]] ConstantBuffer<FrameConstants, ScalarDataLayout> g_frames[];

// The frame constants at uniform-buffer index `frame` (scene::FrameRef::buffer); `offset` is unused.
public FrameConstants loadFrame(uint frame, uint offset)
{
    return g_frames[frame];
}

public float4 worldToClip(FrameConstants f, float3 world)
{
    const float4 p = float4(world, 1.0);
    return float4(dot(p, f.viewProjection[0]), dot(p, f.viewProjection[1]), dot(p, f.viewProjection[2]),
                  dot(p, f.viewProjection[3]));
}

// `world` in the last frame's clip space, without its jitter (M6.4).
public float4 worldToPreviousClip(FrameConstants f, float3 world)
{
    const float4 p = float4(world, 1.0);
    return float4(dot(p, f.previousViewProjection[0]), dot(p, f.previousViewProjection[1]),
                  dot(p, f.previousViewProjection[2]), dot(p, f.previousViewProjection[3]));
}

// The motion a surface point drawn at `position` (SV_Position) made since the last frame, as the
// scene's motion target holds it (M6.4, Scene.h): its place in this frame's image less its place in
// the last frame's, both without their jitter, in texture coordinates. `previousClip` is the point
// in the last frame's clip space (worldToPreviousClip). A point that was behind the last frame's
// camera gets a motion that leaves the image, so nothing is taken from the last frame there.
public float2 sceneMotion(FrameConstants f, float4 position, float4 previousClip)
{
    if (previousClip.w <= 1e-6)
        return float2(2.0, 2.0);
    const float2 now = position.xy * f.target.zw - f.temporal.xy;
    const float2 before = previousClip.xy / previousClip.w * 0.5 + 0.5;
    return now - before;
}

// The dither's offset this frame alone (FrameConstants::temporal.z), read without the rest of the
// constants, for the passes that only discard.
public float frameDitherOffset(uint frame, uint offset)
{
    return g_frames[frame].temporal.z;
}

// The depth of `world` along the view (worldToView's z), metres.
public float viewDepth(FrameConstants f, float3 world)
{
    return dot(float4(world, 1.0), f.worldToView[2]);
}

// The share of the sun's light reaching a surface point `world` with geometric normal `normal`, drawn
// at `pixel` (SV_Position's xy): the shadow function (M6.6, shadow.slang) over the sun's cascades near
// the camera, `baked` (the surface's own baked visibility: its lightmap's, its instance's) beyond
// their reach. What lighting.slang's LightInputs::shadow takes.
public float sunVisibility(FrameConstants f, float3 world, float3 normal, float2 pixel, float baked)
{
    return sunShadow(f.shadow, world, normal, viewDepth(f, world), shadowNoise(pixel, f.temporal.z), baked);
}

// sunVisibility for a point without a surface or a pixel (a particle's corner): one comparison.
public float sunVisibilityAt(FrameConstants f, float3 world, float baked)
{
    return sunShadowPoint(f.shadow, world, viewDepth(f, world), baked);
}

// The radiance the local lights (M6.7, locallight.slang) reflect from surface `s` at `world` towards
// the camera, pre-exposed; drawn at `pixel` (SV_Position's xy), which turns the shadows' taps. Every
// receiver adds it to shade()'s.
public float3 localLights(FrameConstants f, SurfaceInputs s, float3 world, float2 pixel)
{
    return localLightsShade(f.localLights, f.light, s, world, f.cameraPosition.xyz, shadowNoise(pixel, f.temporal.z));
}

// The share of a surface's baked point light (LightInputs::irradiance from the lightmaps) that `world`
// keeps (M6.7): where the baked-fallback lights light it at runtime, none of it.
public float bakedLightShare(FrameConstants f, float3 world)
{
    return localBakedFade(f.localLights, world);
}

// What an opaque surface writes into the scene's targets (M6.4): its lit colour and its motion
// (sceneMotion). The scene's third target, the mask, is the blended draws'.
public struct SceneOut
{
    public float4 colour : SV_Target0;
    public float2 motion : SV_Target1;
};

public SceneOut sceneOut(float4 colour, float2 motion)
{
    SceneOut o;
    o.colour = colour;
    o.motion = motion;
    return o;
}

// The air between the viewer and a surface (decision 12): every native forward surface hands its lit
// colour, premultiplied, through this before it writes it. An opaque surface passes alpha 1; a
// blended one its premultiplied colour and alpha, so the fog (M6.8) is applied as colour times the
// transmittance plus the fog's light times what is left and alpha, and additive and blended draws
// take it alike. `world` is the surface's point.
public float4 air(FrameConstants f, float3 world, float4 premultiplied)
{
    premultiplied = fogSurface(f.fog, f.cameraPosition.xyz, world, premultiplied,
                               f.light.exposure.x * f.light.exposure.z);
    // The cascades' debug tint (M6.6, BF2_REND_VK_SHADOW_DEBUG).
    if ((f.shadow.refs.w & kShadowDebugCascades) != 0)
        premultiplied.rgb *= shadowDebugTint(f.shadow, world, viewDepth(f, world));
    // The local lights per cell (M6.7, BF2_REND_VK_LIGHTS_DEBUG=cells).
    if ((f.localLights.samplers.w & kLocalDebugCells) != 0)
        premultiplied.rgb *= localCellTint(f.localLights, world);
    return premultiplied;
}

// The air between the viewer and a water surface (M5.11), the form of air() for a surface that is
// both seen and seen through: the light it sends towards the viewer (pre-exposed, already weighted by
// its coverage) and the per-channel transmittance the scene behind it is multiplied by. The fog
// (M6.8) dims the water's own light and adds its light where the water covers what is behind; what
// is seen through the water was fogged when it was drawn, so the transmittance is unchanged.
public void airWater(FrameConstants f, float3 world, inout float3 radiance, inout float3 transmittance)
{
    if (!fogActive(f.fog))
        return;
    const float t = fogTransmittance(f.fog, f.cameraPosition.xyz, world);
    const float3 light = fogLight(f.fog, fogDirection(f.cameraPosition.xyz, world)) * (f.light.exposure.x * f.light.exposure.z);
    radiance = radiance * t + light * (1.0 - t) * (1.0 - transmittance);
}
