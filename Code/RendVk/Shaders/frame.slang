// rend-rewrite M2.3, M3.4, M5.2: the 3D scene's frame constants (Scene/Scene.cpp, FrameConstants), imported by
// the shaders that draw into the scene. They live in the frame's transient memory and are read
// through the bindless table: a pass gets the buffer index and byte offset (scene::frame()) in its
// push constants. Since M5.2 it holds the air hook too (air); since M5.4 the wind; since M5.8 the
// view's froxel grid and the decals the surfaces apply (decal.slang); since M5.9 what the particles
// draw with (particledraw.slang); since M5.11 what the water draws with (water.slang) and the air's
// form for it (airWater).
module frame;

import bindless;
import lighting;
import wind;
import froxel;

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
};

public FrameConstants loadFrame(uint buffer, uint offset)
{
    return g_buffers[buffer].Load<FrameConstants>(offset);
}

public float4 worldToClip(FrameConstants f, float3 world)
{
    const float4 p = float4(world, 1.0);
    return float4(dot(p, f.viewProjection[0]), dot(p, f.viewProjection[1]), dot(p, f.viewProjection[2]),
                  dot(p, f.viewProjection[3]));
}

// The air between the viewer and a surface (decision 12): every native forward surface hands its lit
// colour, premultiplied, through this before it writes it. An opaque surface passes alpha 1; a
// blended one its premultiplied colour and alpha, so that once the air exists it is applied as
// colour times the transmittance plus the inscattered light times alpha, and additive and blended
// draws take it alike. `world` is the surface's point. Returns its input unchanged until M6 brings
// the fog and the haze.
public float4 air(FrameConstants f, float3 world, float4 premultiplied)
{
    return premultiplied;
}

// The air between the viewer and a water surface (M5.11), the form of air() for a surface that is
// both seen and seen through: the light it sends towards the viewer (pre-exposed, already weighted by
// its coverage) and the per-channel transmittance the scene behind it is multiplied by. Once the air
// exists (M6) it adds its own light to the first and dims what is seen through the water by the
// second, so the fog changes no interface. Returns its inputs unchanged until then.
public void airWater(FrameConstants f, float3 world, inout float3 radiance, inout float3 transmittance)
{
}
