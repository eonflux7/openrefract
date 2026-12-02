// rend-rewrite M5.11: the water surface (Water/Water.h): its waves, its light and what it lets through.
// Imported by the water's scene entries (waterscene.slang); no entry points of its own.
//
// At a point of a horizontal surface:
// - the waves: each cascade's texture (Water/Blocks.h, WaterFrame) sampled with its mips at the
//   point's x and z, weighted by the surface's waves.xyz: the mean slope gives the normal, and the
//   slopes' variance within the filtered area (the mean square slope less the mean slope squared),
//   with the variance the finest cascade leaves unresolved, widens the highlight (roughness^4 grows
//   by it: a Beckmann-like lobe's mean square slope), so distant water does not sparkle;
// - the light reflected: the shared light model (lighting.slang, shade()) with no diffuse colour and
//   water's reflectance of 0.02, the sun scaled by its visibility at the point;
// - what lies below: the scene's point behind the surface, rebuilt from the scene's depth read in
//   place, gives the length d of water the ray crosses and the depth h under the surface. The scene
//   behind is multiplied per channel by (1 - E) exp(-c (d + h)) (E the light the surface reflects
//   back, c the extinction, h the way down the light behind came), and the water adds the sun's and
//   the sky's light scattered back to the viewer along those d metres (single scattering, isotropic,
//   the light dimmed as it goes down);
// - foam: where the waves fold (the cascades' foam) and along the shore, a rough white surface over
//   the water, hiding what is below;
// - the shore: within the shore fade's depth the whole surface fades out, so it meets the bed
//   without an edge. The shore's depth is the ground's under the point (the heightfield), so what
//   stands in shallow water (grass, posts, legs) takes neither foam nor the fade; h where no ground
//   covers the point.
// Native (README, Rules).
module water;

import bindless;
import frame;
import lighting;
import material;
import ground;

static const float kPi = 3.14159265358979;
// Water's reflectance at normal incidence (an index of 1.33).
static const float kWaterF0 = 0.02;
static const float kWaterIndex = 1.33;
// A view ray that meets nothing behind the surface (the depth's far plane): it crosses this much
// water.
static const float kOpenDepth = 1e4;

public WaterSurface loadWaterSurface(uint buffer, uint address)
{
    return g_buffers[buffer].Load<WaterSurface>(address * kRowBytes);
}

// The sun's visibility at `world` from the frame's map over the ground: 1 without one.
public float waterGroundSunVisibility(FrameConstants f, float3 world)
{
    const WaterFrame w = f.water;
    if (w.refs.y == 0)
        return 1.0;
    uint width, height;
    g_textures2D[w.refs.y].GetDimensions(width, height);
    const float2 texel = float2((world.x - w.sunMap.x) * w.sunMap.z, (world.z - w.sunMap.y) * w.sunMap.w) + 0.5;
    const float4 v = g_textures2D[w.refs.y].SampleLevel(g_samplers[w.refs.w], texel / float2(max(width, 1u), max(height, 1u)), 0.0);
    const uint c = w.refs.z;
    return c == 0 ? v.r : c == 1 ? v.g : c == 2 ? v.b : v.a;
}

// What the surface looks like at a point: the waves' normal, the roughness and the foam.
public struct WaterWaves
{
    public float3 normal;
    public float roughness;  // perceptual
    public float foam;       // 0..1, before the surface's strength
};

float4 sampleCascade(WaterFrame w, uint cascade, float2 xz)
{
    const uint texture = cascade == 0 ? w.cascades.x : cascade == 1 ? w.cascades.y : w.cascades.z;
    const float scale = cascade == 0 ? w.scales.x : cascade == 1 ? w.scales.y : w.scales.z;
    return g_textures2D[texture].Sample(g_samplers[w.cascades.w], xz * scale);
}

public WaterWaves waterWaves(FrameConstants f, WaterSurface m, float3 world)
{
    const WaterFrame w = f.water;
    float2 slope = float2(0.0, 0.0);
    float variance = 0.0;
    float foam = 0.0;
    if (w.cascades.x != 0)
    {
        const float weights[3] = {m.waves.x, m.waves.y, m.waves.z};
        for (uint c = 0; c < kWaterCascades; ++c)
        {
            const float weight = weights[c];
            if (weight <= 0.0)
                continue;
            const float4 t = sampleCascade(w, c, world.xz);
            slope += t.xy * weight;
            variance += max(t.z - dot(t.xy, t.xy), 0.0) * (weight * weight);
            foam += t.w * weight;
        }
        variance += w.scales.w * (m.waves.z * m.waves.z);
    }
    const float a = m.absorption.w * m.absorption.w;
    WaterWaves o;
    o.normal = normalize(float3(-slope.x, 1.0, -slope.y));
    o.roughness = sqrt(sqrt(a * a + variance));
    o.foam = saturate(foam);
    return o;
}

// The light the water sends to the viewer, pre-exposed and through the air (frame.slang, airWater),
// and the per-channel transmittance the scene behind it is multiplied by: the two outputs of the
// water pass's dual-source blend.
public struct WaterShade
{
    public float3 radiance;
    public float3 transmittance;
};

// The surface `m` at `world` on a horizontal surface, seen in pixel `pixel` of the scene, with the
// sun's visibility `sun` there.
public WaterShade shadeWater(FrameConstants f, WaterSurface m, float3 world, float2 pixel, float sun)
{
    const LightFrame L = f.light;
    const WaterWaves waves = waterWaves(f, m, world);
    const float3 camera = f.cameraPosition.xyz;
    const float3 toCamera = camera - world;
    const float3 v = normalize(toCamera);
    const float noV = clamp(dot(waves.normal, v), 1e-4, 1.0);

    // What lies behind: the view depth of the scene's point at this pixel, along the same ray.
    float pathLength = kOpenDepth;
    float depthBelow = kOpenDepth;
    if (f.water.refs.x != 0)
    {
        const float d = g_textures2D[f.water.refs.x].Load(int3(int2(pixel), 0)).r;
        if (d > 0.0)
        {
            const float n = f.depth.x, far = f.depth.y;
            const float behind = n * far / ((far - n) * d + n);  // view depth (reverse-Z)
            const float here = dot(float4(world, 1.0), f.worldToView[2]);
            const float ratio = here > 1e-4 ? behind / here : 1.0;
            pathLength = max(length(toCamera) * (ratio - 1.0), 0.0);
            const float3 bed = camera - toCamera * ratio;
            depthBelow = max(world.y - bed.y, 0.0);
        }
    }

    // Reflection: the sun's highlight and the environment, as any surface reflects them.
    SurfaceInputs s;
    s.baseColour = float3(0.0, 0.0, 0.0);
    s.alpha = 1.0;
    s.normal = waves.normal;
    s.geometricNormal = waves.normal;  // no horizon occlusion: the waves are the geometry
    s.volumeNormal = float3(0.0, 0.0, 0.0);
    s.roughness = waves.roughness;
    s.metalness = 0.0;
    s.occlusion = 1.0;
    s.specularOcclusion = 1.0;
    s.transmission = float3(0.0, 0.0, 0.0);
    s.reflectance = kWaterF0;
    s.clipped = false;
    LightInputs li;
    li.shadow = sun;
    li.irradiance = float3(0.0, 0.0, 0.0);
    // The local lights' highlights too (M6.7).
    const float3 reflected = shade(L, s, world, camera, li) + localLights(f, s, world, pixel);

    // The share of the light crossing the surface: what its specular lobe does not reflect.
    float reflectance = kWaterF0 + (1.0 - kWaterF0) * pow(1.0 - noV, 5.0);
    if (L.params.y == kEnvironmentReady)
    {
        const float2 ab = dfg(L, noV, clamp(waves.roughness, kMinRoughness, 1.0));
        reflectance = kWaterF0 * ab.x + ab.y;
    }
    const float crossing = saturate(1.0 - reflectance);

    // Below: the ray refracted down; the light that comes down from above loses as much again on the
    // way to each point it is scattered from, and the light from the bed on its way down to it.
    const float3 extinction = m.absorption.rgb + m.scattering.rgb;
    const float sinT = sqrt(saturate(1.0 - noV * noV)) / kWaterIndex;
    const float down = sqrt(saturate(1.0 - sinT * sinT));  // the refracted ray's vertical share
    const float3 slowed = extinction * (1.0 + down);
    const float3 inscatterFade = 1.0 - exp(-slowed * pathLength);
    const float3 behind = exp(-extinction * (pathLength + depthBelow));
    // The light at the surface scattered isotropically: the sun's beam (1 / 4 pi of it) and the sky's
    // downwelling light (radiance E / pi over the upper half, 1 / 2 pi of E).
    float3 source = float3(0.0, 0.0, 0.0);
    if (L.sunDirection.w > 0.0)
        source += L.sunIlluminance.rgb * (sun * saturate(-L.sunDirection.y) * (1.0 - kWaterF0) / (4.0 * kPi));
    if (L.params.y == kEnvironmentReady)
        source += environmentIrradiance(L, float3(0.0, 1.0, 0.0)) * (0.5 * L.exposure.z);
    const float3 inscattered = m.scattering.rgb * source / max(slowed, 1e-6) * inscatterFade * L.exposure.x;

    WaterShade o;
    o.radiance = reflected + crossing * inscattered;
    o.transmittance = crossing * behind;

    // The shore's depth: the ground's under the point, else the scene's behind it.
    float shoreDepth = depthBelow;
    if (f.water.ground.x != 0)
    {
        int region;
        const float bed = groundHeight(f.water.ground.x, world.xz, region);
        if (region >= 0)
            shoreDepth = max(world.y - bed, 0.0);
    }

    // Foam: a rough, white, diffuse surface over the water where the waves fold and along the shore.
    const float shoreFoam = m.shore.z * saturate(1.0 - shoreDepth / max(m.shore.y, 1e-3)) * (0.5 + waves.foam);
    const float foam = saturate(waves.foam * m.waves.w + shoreFoam);
    if (foam > 0.0)
    {
        SurfaceInputs fs = s;
        fs.baseColour = m.foam.rgb;
        fs.roughness = m.foam.w;
        fs.reflectance = kDielectricF0;
        fs.normal = normalize(lerp(waves.normal, float3(0.0, 1.0, 0.0), 0.5));
        fs.geometricNormal = fs.normal;
        const float3 foamLight = shade(L, fs, world, camera, li) + localLights(f, fs, world, pixel);
        o.radiance = lerp(o.radiance, foamLight, foam);
        o.transmittance *= 1.0 - foam;
    }

    // The shore: the surface fades in over its first centimetres of depth.
    const float fade = saturate(shoreDepth / max(m.shore.x, 1e-3));
    o.radiance *= fade;
    o.transmittance = lerp(float3(1.0, 1.0, 1.0), o.transmittance, fade);
    airWater(f, world, o.radiance, o.transmittance);
    return o;
}

// Whether the camera is below the horizontal surface at height `height`: the surface is not drawn.
public bool waterSeenFromBelow(FrameConstants f, float height)
{
    return f.cameraPosition.y < height;
}
