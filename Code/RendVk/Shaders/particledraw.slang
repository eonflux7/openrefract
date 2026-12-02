// rend-rewrite M5.9: drawing a particle quad in the GPU scene's one blended pipeline (blended.slang,
// GpuScene.h kQuadRecord; Particle/Particle.h). No entry points of its own.
//
// A quad draw's instance index is its place in the sorted blended list with kQuadRecord set; the
// place's value names its record, which names the particle's instance and pool slot. The vertex stage
// builds the corner for the emitter's draw mode (a camera-facing quad turned by the rotation, one
// stretched along the velocity, one across the emitter's x and z axes, or a ribbon segment joined to
// its neighbours), picks the texture's frames and lights the corner: the sun with its visibility at
// the particle and the sky's irradiance along the corner's normal, which leans outward by the
// emitter's volume, times the colour and its curves, plus the emission, pre-exposed. The fragment
// stage reads the texture (two frames blended; without one a soft disc, or on a velocity-aligned quad a
// streak bright at its head), fades the particle
// into the opaque depth and towards the near plane while the depth can be read, and writes it
// premultiplied through the air hook, additive particles with their alpha taken out. Native
// (README, Rules).
module particledraw;

import bindless;
import frame;
import lighting;
import particle;
import locallight;

// What the vertex stage hands the fragment stage.
public struct ParticleCorner
{
    public float4 position;  // clip space
    public float3 world;
    public float4 colour;    // lit, pre-exposed radiance and opacity
    public float4 uv;        // the two frames' coordinates
    public float4 params;    // x: the frames' blend, y: additive, z: softness (metres), w: 1 a streak
    public uint texture;     // 0: a soft disc
};

// The corner of quad `corner` (0..5, two triangles) as x and y in -1..1.
float2 cornerOf(uint corner)
{
    const float2 corners[6] = {float2(-1.0, -1.0), float2(1.0, -1.0), float2(-1.0, 1.0),
                               float2(-1.0, 1.0), float2(1.0, -1.0), float2(1.0, 1.0)};
    return corners[min(corner, 5u)];
}

float3 safeNormalize(float3 v, float3 fallback)
{
    const float l = dot(v, v);
    return l > 1e-12 ? v * rsqrt(l) : fallback;
}

// The texture's frame at life share `life`: two frames and their blend.
float3 frameOf(ParticleEmitterRecord e, ParticleRecord p, uint seed, float life)
{
    const float count = float(max(e.texture.w, 1u));
    float x;
    float blend = 1.0;
    if ((e.kinds.z & kParticleFrameOverLife) != 0)
        x = min(life * count, count - 0.001);
    else if ((e.kinds.z & kParticleFrameRandom) != 0)
    {
        x = floor(particleRandom(seed, 13) * count);
        blend = 0.0;
    }
    else
        x = p.position.w * e.frames.x + floor(particleRandom(seed, 13) * count);
    const float first = floor(x);
    const float f0 = first - count * floor(first / count);
    const float f1 = (f0 + 1.0) - count * floor((f0 + 1.0) / count);
    return float3(f0, f1, blend * (x - first));
}

float2 frameUv(ParticleEmitterRecord e, float frame, float2 uv)
{
    const float columns = float(max(e.texture.y, 1u)), rows = float(max(e.texture.z, 1u));
    const float column = frame - columns * floor(frame / columns);
    const float row = floor(frame / columns);
    return (float2(column, row) + uv) / float2(columns, rows);
}

// The corner `corner` of the quad draw at sorted place `place` (blended.slang's instance index without
// kQuadRecord), `values` and `records` the blended list's (MeshPush).
public ParticleCorner particleCorner(FrameConstants f, uint values, uint records, uint place, uint corner)
{
    const ParticleFrame pf = f.particles;
    const uint record = g_buffers[values].Load(place * 4);
    const uint4 rec = g_buffers[records].Load4(record * 16);
    const uint index = rec.x & ~kParticleQuad;
    const ParticleInstanceRecord r = loadInstance(pf.buffers.y, index);
    const ParticleEmitterRecord e = loadEmitter(pf.buffers.z, r.refs.x);
    const float2 c = cornerOf(corner);

    // The view's axes in the world (the world-to-view matrix's columns).
    const float3 right = f.worldToView[0].xyz;
    const float3 up = f.worldToView[1].xyz;
    const float3 forward = f.worldToView[2].xyz;

    ParticleRecord p = loadParticle(pf.buffers.x, rec.y);
    float3 centre = particleWorld(e, r, p);
    float3 offset;
    float3 bulge;  // the corner from the quad's centre, which the volume leans the normal towards
    float3 flat;   // the quad's own normal, towards the camera
    float2 uv = c * float2(0.5, -0.5) + 0.5;
    const uint mode = e.kinds.y;
    float widening = 1.0;  // a velocity quad drawn wider than it is: its opacity divided by as much
    if (mode == kParticleDrawRibbon)
    {
        // The segment from p to the next particle; this corner's end is one of them.
        const ParticleRecord q = loadParticle(pf.buffers.x, particleSlot(r, particleOrdinal(p) + 1));
        const float3 a = centre, b = particleWorld(e, r, q);
        const bool atB = c.y > 0.0;
        // The tangent at the end from its neighbours, so that segments meet without gaps.
        float3 tangent = b - a;
        if (atB)
        {
            const ParticleRecord n = loadParticle(pf.buffers.x, particleSlot(r, particleOrdinal(q) + 1));
            if (particleAlive(n) && particleOrdinal(n) == particleOrdinal(q) + 1)
                tangent = particleWorld(e, r, n) - a;
            p = q;
            centre = b;
        }
        else
        {
            const ParticleRecord n = loadParticle(pf.buffers.x, particleSlot(r, particleOrdinal(p) - 1));
            if (particleAlive(n) && particleOrdinal(n) + 1 == particleOrdinal(p))
                tangent = b - particleWorld(e, r, n);
        }
        const float3 toCamera = safeNormalize(f.cameraPosition.xyz - centre, -forward);
        const float3 side = safeNormalize(cross(tangent, toCamera), right);
        const float size = p.shape.x * particleShapeCurve(pf.buffers.w, e, particleLife(p)).x * r.params.z;
        offset = side * (c.x * 0.5 * size);
        bulge = offset;
        flat = toCamera;
        const float along = e.frames.y > 0.0 ? float(particleOrdinal(p)) * e.frames.y : particleLife(p);
        uv = float2(c.x * 0.5 + 0.5, along);
    }
    else
    {
        const float life = particleLife(p);
        const float size = p.shape.x * particleShapeCurve(pf.buffers.w, e, life).x * r.params.z;
        const float sa = sin(p.shape.y), ca = cos(p.shape.y);
        // The corner in the quad's own frame, the pivot on the particle; then turned.
        const float2 q = c * 0.5 - e.frames.zw;
        const float2 turned = float2(ca * q.x - sa * q.y, sa * q.x + ca * q.y);
        flat = -forward;
        if (mode == kParticleDrawVelocity)
        {
            const float3 v = particleVelocity(e, r, p);
            const float3 across = v - forward * dot(v, forward);
            const float3 axis = safeNormalize(across, up);
            const float3 side = safeNormalize(cross(axis, forward), right);
            const float stretched = size * e.shape2.z + sqrt(dot(v, v)) * e.spin.z;
            // At least the least width on screen: the pixels a metre across covers at the particle.
            float width = size;
            if (e.shape2.w > 0.0)
            {
                const float4 a = worldToClip(f, centre), b = worldToClip(f, centre + side);
                if (a.w > 1e-4 && b.w > 1e-4)
                {
                    const float perMetre = length((b.xy / b.w - a.xy / a.w) * f.target.xy * 0.5);
                    const float least = perMetre > 0.0 ? e.shape2.w / perMetre : 0.0;
                    if (width < least)
                    {
                        widening = least / max(width, 1e-6);
                        width = least;
                    }
                }
            }
            const float drawn = max(stretched, width);
            offset = axis * (q.y * drawn) + side * (q.x * width);
            bulge = axis * (c.y * drawn) + side * (c.x * width);
        }
        else if (mode == kParticleDrawOriented)
        {
            const float3 ax = safeNormalize(float3(r.transform[0].x, r.transform[1].x, r.transform[2].x), float3(1.0, 0.0, 0.0));
            const float3 az = safeNormalize(float3(r.transform[0].z, r.transform[1].z, r.transform[2].z), float3(0.0, 0.0, 1.0));
            offset = (ax * turned.x + az * turned.y) * size;
            bulge = (ax * (ca * c.x - sa * c.y) + az * (sa * c.x + ca * c.y)) * size;
            flat = safeNormalize(cross(az, ax), float3(0.0, 1.0, 0.0));
            if (dot(flat, f.cameraPosition.xyz - centre) < 0.0)
                flat = -flat;
        }
        else
        {
            offset = (right * turned.x + up * turned.y) * size;
            bulge = (right * (ca * c.x - sa * c.y) + up * (sa * c.x + ca * c.y)) * size;
        }
    }

    const float life = particleLife(p);
    const uint seed = particleSeed(r.refs.z, particleOrdinal(p));
    const float4 colour = particleColourCurve(pf.buffers.w, e, life) * p.colour;
    const float3 frames = mode == kParticleDrawRibbon ? float3(0.0, 0.0, 0.0) : frameOf(e, p, seed, life);

    // Lit at the corner, its normal leaning outward by the volume.
    const float3 normal = safeNormalize(lerp(flat, safeNormalize(bulge, flat), e.spin.w), flat);
    const LightFrame L = f.light;
    float3 light = float3(0.0, 0.0, 0.0);
    if (e.light.x > 0.0)
    {
        if (L.sunDirection.w > 0.0)
        {
            // Near the camera the sun's cascades at the centre (M6.6), the ground's map beyond.
            const float visibility =
                sunVisibilityAt(f, centre, particleSunVisibility(pf.refs.z, pf.refs.w, pf.refs.y, pf.shade, centre));
            light += L.sunIlluminance.rgb * (saturate(dot(normal, -L.sunDirection.xyz)) * visibility / 3.14159265);
        }
        if (L.params.y == kEnvironmentReady)
            light += environmentIrradiance(L, normal) * L.exposure.z;
        // The local lights at the corner, one shadow comparison each (M6.7).
        light += localLightsAt(f.localLights, centre + offset, normal) / 3.14159265;
        light *= e.light.x;
    }
    const float3 radiance = colour.rgb * (light + e.light.y);

    ParticleCorner o;
    o.world = centre + offset;
    o.position = worldToClip(f, o.world);
    o.colour = float4(radiance * L.exposure.x, saturate(colour.a * r.params.x / widening));
    if (mode == kParticleDrawRibbon)
    {
        // A ribbon over a grid of frames shows the first, once along its length.
        if (e.texture.w > 1)
            uv = frameUv(e, 0.0, float2(uv.x, saturate(uv.y)));
        o.uv = float4(uv, uv);
    }
    else
        o.uv = float4(frameUv(e, frames.x, uv), frameUv(e, frames.y, uv));
    o.params = float4(frames.z, e.light.z, e.light.w, mode == kParticleDrawVelocity && e.texture.x == 0 ? 1.0 : 0.0);
    o.texture = e.texture.x;
    return o;
}

// The pixel of a particle corner's interpolated values at `position` (SV_Position: .w is one over the
// view depth), premultiplied.
public float4 particlePixel(FrameConstants f, float4 position, float3 world, float4 colour, float4 uv, float4 params,
                            uint texture)
{
    if (f.particles.debug.x == 1)
        return float4(1.0, 0.0, 1.0, 1.0);
    float4 texel;
    if (texture != 0)
    {
        const SamplerState s = g_samplers[f.particles.refs.y];
        texel = lerp(g_textures2D[NonUniformResourceIndex(texture)].Sample(s, uv.xy),
                     g_textures2D[NonUniformResourceIndex(texture)].Sample(s, uv.zw), params.x);
    }
    else if (params.w > 0.5)
    {
        // A streak: soft across, fading linearly from its head (v 0, the leading edge) to its tail.
        const float x = uv.x * 2.0 - 1.0;
        const float across = saturate(1.0 - x * x);
        texel = float4(1.0, 1.0, 1.0, across * across * saturate(1.0 - uv.y));
    }
    else
    {
        // A soft disc.
        const float d = length(uv.xy * 2.0 - 1.0);
        const float a = saturate(1.0 - d);
        texel = float4(1.0, 1.0, 1.0, a * a * (3.0 - 2.0 * a));
    }
    float alpha = texel.a * colour.a;
    // Softened into the opaque depth and towards the near plane, while the depth can be read.
    const float softness = params.z;
    if (softness > 0.0 && f.particles.refs.x != 0 && position.w > 0.0 && f.particles.debug.x != 2)
    {
        const float view = 1.0 / position.w;
        const float d = g_textures2D[f.particles.refs.x].Load(int3(int2(position.xy), 0)).r;
        const float n = f.depth.x, far = f.depth.y;
        const float scene = d > 0.0 ? n * far / ((far - n) * d + n) : 1e30;
        alpha *= saturate((scene - view) / softness) * saturate((view - n) / softness);
    }
    const float3 rgb = texel.rgb * colour.rgb * alpha;
    return air(f, world, float4(rgb, alpha * (1.0 - params.y)));
}
