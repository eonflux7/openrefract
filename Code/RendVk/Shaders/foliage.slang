// rend-rewrite M5.4: the foliage surface (Material/Foliage.h), evaluated into the lighting's inputs.
// Imported by the passes that draw it; no entry points of its own.
module foliage;

import bindless;
import material;

// The block at row `address` of the material buffer `buffer` (bindless buffer index).
public FoliageSurface loadFoliage(uint buffer, uint address)
{
    return g_buffers[buffer].Load<FoliageSurface>(address * kRowBytes);
}

// The texture coordinate set the material reads; the geometry stage passes it as SurfacePoint.uv.
public uint foliageTexcoordSet(FoliageSurface m)
{
    return m.params.y & 0xFF;
}

float4 sampleOr(uint texture, uint sampler, float2 uv, float2 dx, float2 dy, float4 absent)
{
    if (texture == 0)
        return absent;
    return g_textures2D[texture].SampleGrad(g_samplers[sampler], uv, dx, dy);
}

// Whether a cut-out surface discards the point with texture coordinates `pointUv` (SurfacePoint.uv):
// evaluateFoliage's `clipped` with only the base colour sampled, for the cut-out prepass.
public bool foliageClipped(FoliageSurface m, float2 pointUv)
{
    if (m.params.w != kAlphaCutout)
        return false;
    const float2 uv = pointUv * m.uvTransform.xy + m.uvTransform.zw;
    const float4 one = float4(1.0, 1.0, 1.0, 1.0);
    return m.baseColour.a * sampleOr(m.textures.x, m.params.x, uv, ddx(uv), ddy(uv), one).a < m.shape.y;
}

// The surface's inputs at `p` (Material/Foliage.h gives the formulas); `vertexOcclusion` is the
// interpolated vertex occlusion (MeshVertex.occlusion, 1 for none). p.normal already faces the
// viewer: the scene entries reverse it on back faces, which volume normals undo. Textures are sampled with explicit gradients,
// so a call in divergent control flow is defined.
public SurfaceInputs evaluateFoliage(FoliageSurface m, SurfacePoint point, float vertexOcclusion)
{
    // Volume normals (kFoliageVolumeNormals) point out of the plant, not off the card: a back face
    // keeps the vertex normal the scene entry reversed, and the diffuse terms and the transmission
    // light the crown with it as one volume (SurfaceInputs.volumeNormal). The reflection is the
    // card's: the normal map bends the card's own face, turned to the viewer, so the highlights
    // break up leaf by leaf instead of spreading over the crown as over one smooth ball. With
    // framebuffer y pointing down the screen, cross(ddx, ddy) of the position faces the viewer.
    SurfacePoint p = point;
    float3 volumeNormal = float3(0.0, 0.0, 0.0);
    const float3 face = cross(ddx(point.position), ddy(point.position));
    if ((m.params.z & kFoliageVolumeNormals) != 0)
    {
        volumeNormal = p.backFace ? -p.normal : p.normal;
        const float faceLength2 = dot(face, face);
        if (faceLength2 > 0.0)
            p.normal = face * rsqrt(faceLength2);
    }
    const uint sampler = m.params.x;
    const float2 uv = p.uv * m.uvTransform.xy + m.uvTransform.zw;
    const float2 duvx = ddx(uv);
    const float2 duvy = ddy(uv);
    const float3x3 frame = tangentFrame(p, uv);

    const float4 one = float4(1.0, 1.0, 1.0, 1.0);
    const float4 base = m.baseColour * sampleOr(m.textures.x, sampler, uv, duvx, duvy, one);
    const float4 orm = sampleOr(m.textures.z, sampler, uv, duvx, duvy, one);
    const float strength = saturate(m.transmission.w * sampleOr(m.textures.w, sampler, uv, duvx, duvy, one).r);

    SurfaceInputs s;
    s.baseColour = base.rgb * (1.0 - strength);
    s.transmission = m.transmission.rgb * base.rgb * strength;
    s.reflectance = kDielectricF0;
    float3 n = float3(0.0, 0.0, 1.0);
    if (m.textures.y != 0)
        n = decodeNormal(sampleOr(m.textures.y, sampler, uv, duvx, duvy, one), m.shape.x);
    s.normal = toWorld(frame, n);
    s.geometricNormal = p.normal;
    s.volumeNormal = volumeNormal;
    s.roughness = lerp(m.surface.x, m.surface.y, orm.g);
    s.metalness = 0.0;
    s.specularOcclusion = m.reflection.x;
    s.occlusion = lerp(1.0, orm.r, m.surface.z) * lerp(1.0, vertexOcclusion, m.surface.w);

    s.alpha = 1.0;
    s.clipped = false;
    if (m.params.w == kAlphaCutout)
        s.clipped = base.a < m.shape.y;
    else if (m.params.w == kAlphaBlended)
        s.alpha = base.a;
    return s;
}
