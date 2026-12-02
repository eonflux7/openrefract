// rend-rewrite M2.3, M3.4: the scene frame's own pass (Scene/Scene.cpp): the debug grid
// (BF2_REND_VK_SCENE_GRID) that checks the camera, the projection and reverse-Z depth. The tonemap
// moved to post.slang in M6.10.
import bindless;
import frame;

// Scene.cpp, Push: one block for every entry point of this module.
struct Push
{
    uint scene;        // unused since the tonemap moved to post.slang (M6.10)
    uint frameBuffer;  // grid: the frame constants (frame.slang, loadFrame)
    uint frameOffset;
    float height;      // grid: the plane's y in world space
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct GridOut
{
    float4 position : SV_Position;
    float3 world : TEXCOORD0;
};

// A square on the plane y = height around the camera, out to the far distance.
[shader("vertex")]
GridOut gridVs(uint id : SV_VertexID)
{
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const float2 corners[6] = { float2(-1, -1), float2(1, -1), float2(1, 1),
                                float2(-1, -1), float2(1, 1), float2(-1, 1) };
    const float2 xz = f.cameraPosition.xz + corners[id] * f.depth.y;
    GridOut o;
    o.world = float3(xz.x, push.height, xz.y);
    o.position = worldToClip(f, o.world);
    return o;
}

// Lines every 10 m (thin) and 100 m (bright), x axis red and z axis blue, fading with distance.
[shader("fragment")]
SceneOut gridPs(GridOut i)
{
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const float2 p = i.world.xz;
    const float2 w = fwidth(p);
    const float2 minor = abs(frac(p / 10.0 - 0.5) - 0.5) * 10.0 / max(w, 1e-4);
    const float2 major = abs(frac(p / 100.0 - 0.5) - 0.5) * 100.0 / max(w, 1e-4);
    const float lineMinor = 1.0 - saturate(min(minor.x, minor.y));
    const float lineMajor = 1.0 - saturate(min(major.x, major.y) * 0.5);
    float3 colour = float3(0.6, 0.6, 0.6);
    if (abs(p.y) < w.y * 1.5)
        colour = float3(1.0, 0.1, 0.1);  // z = 0: the x axis
    if (abs(p.x) < w.x * 1.5)
        colour = float3(0.1, 0.2, 1.0);  // x = 0: the z axis
    const float fade = 1.0 - saturate(length(i.world - f.cameraPosition.xyz) / f.depth.y);
    const float alpha = max(lineMinor * 0.35, lineMajor) * fade;
    if (alpha <= 0.0)
        discard;
    return sceneOut(float4(colour, alpha), sceneMotion(f, i.position, worldToPreviousClip(f, i.world)));
}
