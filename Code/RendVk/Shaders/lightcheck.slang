// rend-rewrite M3.4: the lighting check's shader (Light/Check.cpp). A full-screen triangle drawn
// into a row of float pixels, one case per pixel: each shades a surface point with the frame's
// light (Shaders/lighting.slang) or reads the environment's irradiance alone. Nothing here is drawn
// on screen.
import bindless;
import material;
import lighting;

// Light/Check.cpp, Case.
struct Case
{
    float4 normal;   // xyz: the surface normal; w: 0 shade, 1 the irradiance at the normal
    float4 view;     // xyz: towards the camera
    float4 base;     // rgb: base colour; a: metalness
    float4 surface;  // x: roughness, y: occlusion, z: shadow, w: transmission (grey)
};

// Light/Check.cpp, Push.
struct Push
{
    uint caseBuffer;
    uint caseOffset;
    uint lightBuffer;
    uint lightOffset;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

[shader("vertex")]
float4 vsMain(uint vertex : SV_VulkanVertexID) : SV_Position
{
    const float2 p = float2(vertex == 1 ? 3.0 : -1.0, vertex == 2 ? 3.0 : -1.0);
    return float4(p, 0.0, 1.0);
}

[shader("fragment")]
float4 psMain(float4 position : SV_Position) : SV_Target0
{
    const Case c = g_buffers[push.caseBuffer].Load<Case>(push.caseOffset + uint(position.x) * 64);
    const LightFrame L = loadLight(push.lightBuffer, push.lightOffset);
    const float3 n = normalize(c.normal.xyz);
    if (c.normal.w != 0.0)
        return float4(environmentIrradiance(L, n), 1.0);
    SurfaceInputs s;
    s.transmission = c.surface.www;
    s.reflectance = kDielectricF0;
    s.baseColour = c.base.rgb;
    s.alpha = 1.0;
    s.normal = n;
    s.geometricNormal = n;
    s.volumeNormal = float3(0.0, 0.0, 0.0);
    s.roughness = c.surface.x;
    s.metalness = c.base.a;
    s.occlusion = c.surface.y;
    s.specularOcclusion = c.view.w;
    s.clipped = false;
    LightInputs li;
    li.shadow = c.surface.z;
    li.irradiance = float3(0.0, 0.0, 0.0);
    return float4(shade(L, s, float3(0.0, 0.0, 0.0), normalize(c.view.xyz), li), 1.0);
}
