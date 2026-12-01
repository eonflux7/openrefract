// rend-rewrite M5.12: an impostor atlas's mips (Impostor/Impostor.cpp, bakeOne). Each texel of mip
// `mip` averages the four of the mip above it: coverage plainly, and colour, normal, depth and
// transmission weighted by coverage, so the empty space round a view does not darken or flatten its
// edges. Views are whole texels at every mip, so none bleeds into another. The coverage at the
// material's cutoff is kept afterwards by Texture/Coverage.h. Native (README, Rules).
import bindless;
import material;
import lighting;
import meshscene;

struct MipPush
{
    uint albedoSource;
    uint normalSource;
    uint albedoTarget;
    uint normalTarget;
    uint mip;
    uint size;
    uint pad0;
    uint pad1;
};
[[vk::push_constant]] ConstantBuffer<MipPush> push;

[shader("compute")]
[numthreads(8, 8, 1)]
void csMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= push.size || id.y >= push.size)
        return;
    float coverage = 0.0;
    float3 colour = float3(0.0, 0.0, 0.0);
    float3 normal = float3(0.0, 0.0, 0.0);
    float depth = 0.0;
    float share = 0.0;
    for (uint k = 0; k < 4; ++k)
    {
        const int3 at = int3(int2(id.xy * 2 + uint2(k & 1, k >> 1)), int(push.mip) - 1);
        const float4 a = g_textures2D[push.albedoSource].Load(at);
        const float4 n = g_textures2D[push.normalSource].Load(at);
        coverage += a.a;
        colour += meshSrgbToLinear(a.rgb) * a.a;
        normal += meshOctDecode(n.xy) * a.a;
        depth += n.z * a.a;
        share += n.w * a.a;
    }
    float4 albedo = float4(0.0, 0.0, 0.0, 0.0);
    float4 nd = float4(0.5, 0.5, 0.0, 0.0);
    if (coverage > 0.0)
    {
        albedo = float4(meshLinearToSrgb(colour / coverage), 0.25 * coverage);
        const float3 n = dot(normal, normal) > 1e-8 ? normalize(normal) : float3(0.0, 1.0, 0.0);
        nd = float4(meshOctEncode(n), depth / coverage, share / coverage);
    }
    g_storage[push.albedoTarget].Store(id.xy, albedo);
    g_storage[push.normalTarget].Store(id.xy, nd);
}
