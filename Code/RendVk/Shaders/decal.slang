// rend-rewrite M5.8: decals applied to a surface's inputs before lighting (Decal/Decal.h), imported by
// the surfaces that take decals (meshscene.slang's meshShade, grounddraw.slang). No entry points of
// its own.
//
// The frame's decals are binned into the view's froxel grid in age order (decision 16); a pixel walks
// the items of its cell, oldest first, so a newer decal lies over an older one. An item applies where
// the pixel lies inside its box, on its owner's pixels only (a world decal's owner is any surface that
// takes world decals), faded by the angle between the surface's normal and the box's axis. Where it
// covers, it replaces the surface's colour, and its roughness and metalness where it has them, and
// bends the normal by its normal map. Native (README, Rules).
module decal;

import bindless;
import frame;
import froxel;
import material;

// The ground's instance for applyDecals: no instance of the GPU scene; it takes world decals.
public static const uint kDecalGround = 0xFFFFFFFE;

// Applies the frame's decals at `world` to `s`, for a pixel of `instance` (its row in the GPU scene,
// or kDecalGround), which takes world decals when `worldDecals` is set. Call in uniform control
// flow: it takes the derivatives of `world`.
public void applyDecals(FrameConstants f, float3 world, uint instance, bool worldDecals, inout SurfaceInputs s)
{
    const DecalFrame df = f.decals;
    const float3 dpdx = ddx(world);
    const float3 dpdy = ddy(world);
    const uint words = froxelWords(df.list);
    if (words == 0)
        return;
    const float4 clip = worldToClip(f, world);
    const float2 pixel = (clip.xy / clip.w * 0.5 + 0.5) * f.target.xy;
    const float depth = dot(float4(world, 1.0), f.worldToView[2]);
    const FroxelCell cell = froxelCell(f.froxel, pixel, depth);
    const float3 normal = s.normal;
    const SamplerState sampler = g_samplers[df.items.y];
    for (uint w = 0; w < words; ++w)
    {
        uint bits = froxelBits(df.list, cell, w);
        while (bits != 0)
        {
            const uint b = firstbitlow(bits);
            bits &= bits - 1;
            const DecalItem it = g_buffers[df.items.x].Load<DecalItem>((w * 32 + b) * kDecalItemBytes);
            if (it.refs.z == kDecalNoOwner ? !worldDecals : it.refs.z != instance)
                continue;
            const float4 p4 = float4(world, 1.0);
            const float3 p = float3(dot(p4, it.toBox[0]), dot(p4, it.toBox[1]), dot(p4, it.toBox[2]));
            if (any(abs(p) > 1.0))
                continue;
            // The angle fade, and a soft edge along the axis so a box does not cut off at its end.
            const float facing = dot(normal, it.axis.xyz);
            const float angle = saturate((facing - it.surface.w) / max(it.surface.z - it.surface.w, 1e-4));
            const float edge = saturate((1.0 - abs(p.y)) * 4.0);
            float cover = it.axis.w * angle * edge;
            if (cover <= 0.0)
                continue;
            const float2 uv = it.uv.xy + (p.xz * 0.5 + 0.5) * it.uv.zw;
            const float2 du = 0.5 * it.uv.zw;
            const float2 uvdx = float2(dot(dpdx, it.toBox[0].xyz), dot(dpdx, it.toBox[2].xyz)) * du;
            const float2 uvdy = float2(dot(dpdy, it.toBox[0].xyz), dot(dpdy, it.toBox[2].xyz)) * du;
            const float4 texel = g_textures2D[NonUniformResourceIndex(it.refs.x)].SampleGrad(sampler, uv, uvdx, uvdy);
            cover *= texel.a;
            if (cover <= 0.0)
                continue;
            s.baseColour = lerp(s.baseColour, texel.rgb * it.colour.rgb, cover);
            if (it.surface.x >= 0.0)
                s.roughness = lerp(s.roughness, it.surface.x, cover);
            if (it.surface.y >= 0.0)
                s.metalness = lerp(s.metalness, it.surface.y, cover);
            if (it.refs.y != 0)
            {
                const float4 n = g_textures2D[NonUniformResourceIndex(it.refs.y)].SampleGrad(sampler, uv, uvdx, uvdy);
                // The map's frame: u along the box's x, v along its z, each the way its texture
                // coordinates grow.
                float3 t = it.toBox[0].xyz * (it.uv.z < 0.0 ? -1.0 : 1.0);
                float3 bt = it.toBox[2].xyz * (it.uv.w < 0.0 ? -1.0 : 1.0);
                t = normalize(t - s.normal * dot(s.normal, t));
                bt = normalize(bt - s.normal * dot(s.normal, bt));
                const float3 tn = decodeNormal(n, it.colour.a);
                const float3 bent = normalize(tn.x * t + tn.y * bt + tn.z * s.normal);
                s.normal = normalize(lerp(s.normal, bent, cover));
            }
        }
    }
}
