// rend-rewrite M2.3: the scene frame's own passes (Scene/Scene.cpp): the tonemap from the linear
// RGBA16F scene into the UNORM swapchain, and the debug grid (BF2_REND_VK_SCENE_GRID) that checks
// the camera, the projection and reverse-Z depth.
import bindless;
import frame;

// Scene.cpp, Push: one block for every entry point of this module.
struct Push
{
    uint scene;        // tonemap: the scene colour target's table index
    uint frameBuffer;  // grid: the frame constants (frame.slang, loadFrame)
    uint frameOffset;
    float height;      // grid: the plane's y in world space
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct FullscreenOut
{
    float4 position : SV_Position;
};

// One triangle that covers the target.
[shader("vertex")]
FullscreenOut fullscreenVs(uint id : SV_VertexID)
{
    const float2 uv = float2((id << 1) & 2, id & 2);
    FullscreenOut o;
    o.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

// The sRGB transfer function: linear to the gamma space the swapchain and the menu are in.
float3 linearToSrgb(float3 c)
{
    const float3 low = c * 12.92;
    const float3 high = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return select(c <= 0.0031308, low, high);
}

// The trivial tonemap: clamp to 0..1 and encode as sRGB. The scene target and the swapchain are
// the same size, so each pixel reads its own texel.
[shader("fragment")]
float4 tonemapPs(FullscreenOut i) : SV_Target0
{
    const float3 c = g_textures2D[push.scene].Load(int3(int2(i.position.xy), 0)).rgb;
    return float4(linearToSrgb(saturate(c)), 1.0);
}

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
float4 gridPs(GridOut i) : SV_Target0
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
    return float4(colour, alpha);
}
