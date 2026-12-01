// rend-rewrite M3.3: the material system's shader side (Material/Material.h), imported by every
// shading model. It holds the parameter blocks (Material/Blocks.h, shared with C++), what a model's
// evaluation takes (SurfacePoint) and gives (SurfaceInputs, the lighting's inputs), and the normal
// mapping helpers the models share. Linear space throughout.
module material;

import bindless;

#include "Material/Blocks.h"

// A point on a surface as the geometry gives it, in world space.
public struct SurfacePoint
{
    public float3 position;
    public float3 normal;   // the interpolated vertex normal, unit length, facing the viewer
    // Whether the point lies on a back face, its normal reversed to face the viewer (M5.5): the
    // foliage surface's volume normals undo the reversal.
    public bool backFace;
    // xyz: the tangent, along increasing u; w: the sign s for which s * cross(normal, tangent)
    // points along increasing v. w = 0: no tangent; the frame is built from screen derivatives.
    public float4 tangent;
    public float2 uv;       // the model's main texture coordinate set, untransformed
    public float2 detailUv; // its detail set, likewise
};

// What a shading model gives the lighting.
// The reflectance at normal incidence of most dielectrics (SurfaceInputs.reflectance).
public static const float kDielectricF0 = 0.04;

public struct SurfaceInputs
{
    public float3 baseColour;  // linear
    public float alpha;        // 1 unless blended
    public float3 normal;      // world space, unit length
    // The surface's normal before its normal map: the geometry's, world space, unit length, facing
    // the viewer. The environment's reflection fades where `normal` bends it below this surface
    // (horizon occlusion, lighting.slang).
    public float3 geometricNormal;
    // A normal for the diffuse terms and the transmission in place of `normal`, or zero for none:
    // the foliage's volume normals (M5.5), which light a crown as one volume while its cards
    // reflect off their own faces.
    public float3 volumeNormal;
    public float roughness;    // perceptual, 0..1
    public float metalness;
    public float occlusion;    // ambient occlusion, 1 for none
    // Specular occlusion, 0..1, 1 for none: the share of its reflection the surface's small-scale
    // geometry, finer than the mesh and its normal map, leaves visible (cavity), at normal incidence
    // and grazing alike: grass blades, leaves among leaves, fabric fibres, porous or dusty surfaces.
    // The light it hides is absorbed, not added to the diffuse.
    public float specularOcclusion;
    // Diffuse transmission (M5.4), linear RGB: the share of the light arriving at the back face that
    // leaves the front as a Lambert term, for thin surfaces such as leaves. 0 for every surface
    // that is not thin; a model that transmits takes it from what it reflects, so the reflected
    // diffuse colour (baseColour times one less metalness) plus this stays within 1.
    public float3 transmission;
    // A dielectric's reflectance at normal incidence, F0 (since M5.11): kDielectricF0, 0.04, for most
    // surfaces; water's is 0.02 (an index of 1.33). Metals take theirs from the base colour.
    public float reflectance;
    public bool clipped;       // cut out: the pixel is discarded
};

// The tangent frame at `p` for texture coordinates `uv`, as rows: tangent, bitangent, normal.
// Derivatives are taken whether or not they are used, so callers in divergent control flow still
// get defined values.
public float3x3 tangentFrame(SurfacePoint p, float2 uv)
{
    const float3 n = p.normal;
    const float3 dp1 = ddx(p.position);
    const float3 dp2 = ddy(p.position);
    const float2 duv1 = ddx(uv);
    const float2 duv2 = ddy(uv);
    if (p.tangent.w != 0.0)
    {
        const float3 t = normalize(p.tangent.xyz - n * dot(n, p.tangent.xyz));
        return float3x3(t, cross(n, t) * p.tangent.w, n);
    }
    // The surface gradients of u and v (a cotangent frame), without a tangent attribute.
    const float3 dp2perp = cross(dp2, n);
    const float3 dp1perp = cross(n, dp1);
    const float sign = dot(dp1, dp2perp) < 0.0 ? -1.0 : 1.0;
    const float3 t = (dp2perp * duv1.x + dp1perp * duv2.x) * sign;
    const float3 b = (dp2perp * duv1.y + dp1perp * duv2.y) * sign;
    // Each axis to unit length, as a vertex tangent frame has them, so both frames bend a normal
    // map alike. Texture coordinates that do not change across the pixel give no frame.
    const float tt = dot(t, t);
    const float bb = dot(b, b);
    if (tt <= 0.0 || bb <= 0.0)
        return float3x3(float3(1.0, 0.0, 0.0), float3(0.0, 0.0, 1.0), n);
    return float3x3(t * rsqrt(tt), b * rsqrt(bb), n);
}

// A tangent-space normal from a normal map's texel: x and y in red and green, z rebuilt; x and y
// scaled by `scale`.
public float3 decodeNormal(float4 texel, float scale)
{
    const float2 xy = texel.xy * 2.0 - 1.0;
    const float z = sqrt(saturate(1.0 - dot(xy, xy)));
    return normalize(float3(xy * scale, z));
}

// The detail normal `detail` reoriented onto `base` (reoriented normal mapping), both tangent-space
// unit normals.
public float3 reorient(float3 base, float3 detail)
{
    const float3 t = base + float3(0.0, 0.0, 1.0);
    const float3 u = detail * float3(-1.0, -1.0, 1.0);
    return normalize(t * (dot(t, u) / t.z) - u);
}

// A tangent-space vector in world space.
public float3 toWorld(float3x3 frame, float3 v)
{
    return normalize(v.x * frame[0] + v.y * frame[1] + v.z * frame[2]);
}
