// rend-rewrite M6.7: the local lights' measurement (Lights/Lights.h, measure): the luminance the
// shading (locallight.slang's falloff, lighting.slang's shadePoint) gives a white Lambert surface
// facing a light at a distance, unshadowed and not pre-exposed, written for the CPU to read back.
// One thread per request. Native (README, Rules).
import bindless;
import material;
import lighting;
import locallight;

[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Lights.cpp, MeasurePush.
struct MeasurePush
{
    uint requests;  // LocalLight records from requestsOffset, each followed by a row whose x is the distance
    uint requestsOffset;
    uint count;
    uint out;       // a float4 per request: rgb the luminance, cd/m2
};
[[vk::push_constant]] ConstantBuffer<MeasurePush> push;

[shader("compute")]
[numthreads(64, 1, 1)]
void csMeasure(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= push.count)
        return;
    const LocalLight l = g_rw[push.requests].Load<LocalLight>(push.requestsOffset + id.x * 80);
    const float distance = asfloat(g_rw[push.requests].Load(push.requestsOffset + id.x * 80 + 64));
    const float3 world = l.position.xyz + float3(0.0, -distance, 0.0);
    SurfaceInputs s;
    s.transmission = float3(0.0, 0.0, 0.0);
    s.reflectance = 0.0;
    s.baseColour = float3(1.0, 1.0, 1.0);
    s.alpha = 1.0;
    s.normal = float3(0.0, 1.0, 0.0);
    s.geometricNormal = s.normal;
    s.volumeNormal = float3(0.0, 0.0, 0.0);
    s.roughness = 1.0;
    s.metalness = 0.0;
    s.occlusion = 1.0;
    s.specularOcclusion = 1.0;
    s.clipped = false;
    LightFrame L = (LightFrame)0;
    const PointShading p = preparePoint(L, s, world, world + float3(0.0, 1.0, 0.0));
    float3 toLight;
    float d;
    const float3 e = localIlluminance(l, world, toLight, d);
    g_rw[push.out].Store4(id.x * 16, asuint(float4(shadePoint(p, s, toLight, d, l.intensity.w, e), 1.0)));
}
