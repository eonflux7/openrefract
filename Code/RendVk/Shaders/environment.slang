// rend-rewrite M3.4: the environment's passes (Light/Environment.cpp). Full-screen triangles drawn
// once per target face and mip level when the environment is captured, and once at start-up for the
// DFG table:
// - prefilterPs: one mip level of one face of the specular cube, the captured cube convolved with
//   the GGX lobe of that level's roughness (importance sampled, with filtered importance sampling
//   reading coarser mips of the source for the wider samples, Krivanek and Colbert 2008);
// - shPs: the nine SH coefficients of the captured cube's radiance, one per pixel of a 9x1 target;
// - dfgPs: Karis's split-sum table, by NoV along x and perceptual roughness along y;
// - fillPs: a face of a known environment, for the lighting check (Light/Check.cpp).
// Cube faces follow Vulkan's cube map convention (cubeDirection).
import bindless;
import lighting;

// Environment.cpp, Push: one block for every entry point.
struct Push
{
    uint source;        // the source cube (bindless cube index)
    uint sampler;       // linear, clamped
    uint face;          // the target face, 0 to 5: +x, -x, +y, -y, +z, -z
    uint mode;          // fillPs: 0 uniform, 1 value above the horizon (y > 0) and value2 below
    float roughness;    // prefilterPs: the target level's perceptual roughness
    float sourceSize;   // the source cube's face size at mip 0, in texels
    uint sampleCount;   // prefilterPs, dfgPs
    float sourceMips;   // the source cube's mip count; shPs reads its mip `shMip`
    float4 value;       // fillPs
    float4 value2;
    float2 invSize;     // 1 / the target's width and height
    float shMip;
    float pad;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

static const float kPi = 3.14159265358979;

[shader("vertex")]
float4 fullscreenVs(uint vertex : SV_VulkanVertexID) : SV_Position
{
    const float2 p = float2(vertex == 1 ? 3.0 : -1.0, vertex == 2 ? 3.0 : -1.0);
    return float4(p, 0.0, 1.0);
}

// The direction through texture coordinate `uv` (0..1, v down the face) of cube face `face`.
float3 cubeDirection(uint face, float2 uv)
{
    const float2 c = uv * 2.0 - 1.0;
    switch (face)
    {
    case 0: return float3(1.0, -c.y, -c.x);
    case 1: return float3(-1.0, -c.y, c.x);
    case 2: return float3(c.x, 1.0, c.y);
    case 3: return float3(c.x, -1.0, -c.y);
    case 4: return float3(c.x, -c.y, 1.0);
    default: return float3(-c.x, -c.y, -1.0);
    }
}

float radicalInverse(uint bits)
{
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}

float2 hammersley(uint i, uint count)
{
    return float2((float(i) + 0.5) / float(count), radicalInverse(i));
}

// A half vector around `n` drawn from the GGX distribution of linear roughness `a`.
float3 sampleGgx(float2 xi, float a, float3 n)
{
    const float phi = 2.0 * kPi * xi.x;
    const float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (a * a - 1.0) * xi.y));
    const float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
    const float3 up = abs(n.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 t = normalize(cross(up, n));
    const float3 b = cross(n, t);
    return normalize(t * (sinTheta * cos(phi)) + b * (sinTheta * sin(phi)) + n * cosTheta);
}

[shader("fragment")]
float4 prefilterPs(float4 position : SV_Position) : SV_Target0
{
    const float3 n = normalize(cubeDirection(push.face, position.xy * push.invSize));
    const TextureCube source = g_texturesCube[push.source];
    const SamplerState s = g_samplers[push.sampler];
    if (push.roughness <= 0.0)
        return float4(source.SampleLevel(s, n, 0.0).rgb, 1.0);

    // The view is along the normal (v = n = r), as split-sum prefiltering assumes.
    const float a = push.roughness * push.roughness;
    const float texelSolidAngle = 4.0 * kPi / (6.0 * push.sourceSize * push.sourceSize);
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight = 0.0;
    for (uint i = 0; i < push.sampleCount; ++i)
    {
        const float3 h = sampleGgx(hammersley(i, push.sampleCount), a, n);
        const float noH = saturate(dot(n, h));
        const float3 l = 2.0 * noH * h - n;
        const float noL = dot(n, l);
        if (noL <= 0.0)
            continue;
        // pdf(l) = D noH / (4 voH), and voH = noH here.
        const float pdf = distributionGgx(noH, a) * 0.25;
        const float sampleSolidAngle = 1.0 / (float(push.sampleCount) * pdf + 1e-6);
        const float lod = clamp(0.5 * log2(sampleSolidAngle / texelSolidAngle) + 1.0, 0.0, push.sourceMips - 1.0);
        sum += source.SampleLevel(s, l, lod).rgb * noL;
        weight += noL;
    }
    return float4(sum / max(weight, 1e-6), 1.0);
}

[shader("fragment")]
float4 shPs(float4 position : SV_Position) : SV_Target0
{
    const uint coefficient = uint(position.x);
    const TextureCube source = g_texturesCube[push.source];
    const SamplerState s = g_samplers[push.sampler];
    const uint size = max(uint(push.sourceSize) >> uint(push.shMip), 1u);
    float3 sum = float3(0.0, 0.0, 0.0);
    float total = 0.0;
    for (uint face = 0; face < 6; ++face)
        for (uint y = 0; y < size; ++y)
            for (uint x = 0; x < size; ++x)
            {
                const float2 uv = (float2(x, y) + 0.5) / float(size);
                const float2 c = uv * 2.0 - 1.0;
                // The texel's solid angle: its area on the unit cube over the cube of its distance.
                const float solidAngle = 4.0 / (float(size * size) * pow(1.0 + dot(c, c), 1.5));
                const float3 d = normalize(cubeDirection(face, uv));
                float basis[9];
                shBasis(d, basis);
                // At the texel's centre the linear filter reads the texel alone.
                sum += source.SampleLevel(s, d, push.shMip).rgb * (basis[coefficient] * solidAngle);
                total += solidAngle;
            }
    // The texels' solid angles sum to slightly more or less than the sphere's; normalise to it.
    return float4(sum * (4.0 * kPi / total), 1.0);
}

[shader("fragment")]
float2 dfgPs(float4 position : SV_Position) : SV_Target0
{
    const float noV = position.x * push.invSize.x;
    const float roughness = position.y * push.invSize.y;
    const float a = roughness * roughness;
    const float3 n = float3(0.0, 0.0, 1.0);
    const float3 v = float3(sqrt(1.0 - noV * noV), 0.0, noV);
    float2 sum = float2(0.0, 0.0);
    for (uint i = 0; i < push.sampleCount; ++i)
    {
        const float3 h = sampleGgx(hammersley(i, push.sampleCount), a, n);
        const float voH = saturate(dot(v, h));
        const float3 l = 2.0 * voH * h - v;
        const float noL = saturate(l.z);
        const float noH = saturate(h.z);
        if (noL <= 0.0)
            continue;
        // The estimator f noL / pdf without Fresnel: 4 V noL voH / noH.
        const float g = 4.0 * visibilitySmithGgx(noV, noL, a) * noL * voH / max(noH, 1e-6);
        const float fc = pow(1.0 - voH, 5.0);
        sum += float2((1.0 - fc) * g, fc * g);
    }
    return sum / float(push.sampleCount);
}

[shader("fragment")]
float4 fillPs(float4 position : SV_Position) : SV_Target0
{
    if (push.mode == 0)
        return push.value;
    const float3 d = cubeDirection(push.face, position.xy * push.invSize);
    return d.y > 0.0 ? push.value : push.value2;
}
