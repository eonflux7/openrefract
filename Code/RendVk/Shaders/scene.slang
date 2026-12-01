// rend-rewrite M2.3, M3.4: the scene frame's own passes (Scene/Scene.cpp): the tonemap from the linear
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

// AgX (Sobotka), in the polynomial fit of its default contrast curve (Wrensch 2023): the scene's
// pre-exposed linear Rec. 709 values into display values, then encoded as sRGB. M6 settles the
// look. The scene target and the swapchain are the same size, so each pixel reads its own texel.
float3 agx(float3 c)
{
    // Into AgX's working space (the inset), as a log2 exposure range mapped to 0..1.
    const float3x3 inset = float3x3(float3(0.842479062253094, 0.0423282422610123, 0.0423756549057051),
                                    float3(0.0784335999999992, 0.878468636469772, 0.0784336),
                                    float3(0.0792237451477643, 0.0791661274605434, 0.879142973793104));
    const float3x3 outset = float3x3(float3(1.19687900512017, -0.0528968517574562, -0.0529716355144438),
                                     float3(-0.0980208811401368, 1.15190312990417, -0.0980434501171241),
                                     float3(-0.0990297440797205, -0.0989611768448433, 1.15107367264116));
    const float minEv = -12.47393;
    const float maxEv = 4.026069;
    float3 x = mul(max(c, 0.0), inset);
    x = clamp(log2(max(x, 1e-10)), minEv, maxEv);
    x = (x - minEv) / (maxEv - minEv);
    const float3 x2 = x * x;
    const float3 x4 = x2 * x2;
    x = 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
    // Back out of the working space, and from the curve's 2.2 power to linear display values.
    x = mul(x, outset);
    return pow(saturate(x), 2.2);
}

[shader("fragment")]
float4 tonemapPs(FullscreenOut i) : SV_Target0
{
    const float3 c = g_textures2D[push.scene].Load(int3(int2(i.position.xy), 0)).rgb;
    return float4(linearToSrgb(agx(c)), 1.0);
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
