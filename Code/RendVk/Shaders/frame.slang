// rend-rewrite M2.3, M2.8, M2.9: the 3D scene's frame constants (Scene/Scene.cpp, FrameConstants), imported by
// the shaders that draw into the scene. They live in the frame's transient memory and are read
// through the bindless table: a pass gets the buffer index and byte offset (scene::frame()) in its
// push constants.
module frame;

import bindless;
import lighting;

public struct FrameConstants
{
    // Columns of the world-to-clip matrix, reverse-Z, with y already pointing down as Vulkan's clip
    // space has it: clip component j is dot(float4(world, 1), viewProjection[j]).
    public float4 viewProjection[4];
    public float4 worldToView[4];   // columns, likewise
    public float4 cameraPosition;   // world space; w is 1
    public float4 depth;            // near and far distance
    public float4 target;           // the scene target's width, height and their reciprocals

    // The frame's light (scene::Lighting), linear colours as the light manager gives them.
    public float4 sunDirection;     // xyz: the direction the sunlight travels, world space
    public float4 sunColour;        // the static meshes' sun
    public float4 skyColour;        // the static meshes' sky
    public float4 treeSunColour;
    public float4 treeAmbientColour;
    public float4 pointColour;      // the baked point lights (a lightmap's red channel)
    // The terrain's own light (M2.9): its sun and GI colours as the terrain file and the console set
    // them (Terrain::getSunColorRaw, getGIColorRaw), the values retail's terrain shader reads.
    public float4 terrainSunColour;
    public float4 terrainGIColour;
    // x: the scene value of the M2 retail-shaped shaders' output 1 (Scene.cpp); removed with them.
    public float4 retail;

    // The native light (M3.4, Light/Blocks.h): sun, exposure, environment.
    public LightFrame light;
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
