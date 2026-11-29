// rend-rewrite M2.3, M3.4: the 3D scene's frame constants (Scene/Scene.cpp, FrameConstants), imported by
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
