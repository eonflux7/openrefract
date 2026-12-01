// rend-rewrite M3.4: the native lighting (Light/Light.h). Imported by every pass that lights a
// surface; no entry points of its own.
//
// The model: a Lambert diffuse and a GGX specular lobe (Trowbridge-Reitz distribution,
// height-correlated Smith visibility, Schlick Fresnel), metal/roughness with the surface's dielectric
// reflectance (SurfaceInputs.reflectance: 0.04 for most, since M5.11) and the specular times the
// surface's specular occlusion (SurfaceInputs.specularOcclusion, its cavity), lit by
// - the sun, a directional light, times the shadow input;
// - diffuse irradiance computed ahead of time (baked light), when the caller gives it;
// - the environment: diffuse from its nine SH coefficients, specular from its prefiltered cube
//   with the split-sum approximation, both with the occlusion input (specular occlusion derived
//   from it, and the specular also faded where the normal map bends the reflection below the
//   geometric surface: horizon occlusion), and the multiple-scattering energy that a single GGX lobe loses added back
//   (Fdez-Aguera 2019), so a white furnace reflects all its light at any roughness;
// - and, for thin surfaces, diffuse transmission: the sun and the environment on the back face, a
//   Lambert term about the reversed normal times the surface's transmission (M5.4).
// A surface with a volume normal (foliage) takes its diffuse terms and transmission about that
// normal and its specular about its own.
// Everything is linear; the result is pre-exposed (Light/Blocks.h).
module lighting;

import bindless;
import material;

#include "Light/Blocks.h"

static const float kPi = 3.14159265358979;
// Below this perceptual roughness the specular peak is narrower than a pixel and fp32 runs out of
// range; the lighting clamps to it.
public static const float kMinRoughness = 0.045;

public LightFrame loadLight(uint buffer, uint offset)
{
    return g_buffers[buffer].Load<LightFrame>(offset);
}

// The nine real SH basis functions at unit direction `d`, bands 0 to 2.
public void shBasis(float3 d, out float y[9])
{
    y[0] = 0.282095;
    y[1] = 0.488603 * d.y;
    y[2] = 0.488603 * d.z;
    y[3] = 0.488603 * d.x;
    y[4] = 1.092548 * d.x * d.y;
    y[5] = 1.092548 * d.y * d.z;
    y[6] = 0.315392 * (3.0 * d.z * d.z - 1.0);
    y[7] = 1.092548 * d.x * d.z;
    y[8] = 0.546274 * (d.x * d.x - d.y * d.y);
}

// The environment's irradiance at normal `n` divided by pi: the radiance a white Lambert surface
// reflects (Ramamoorthi and Hanrahan 2001: the clamped cosine's bands scale by 1, 2/3 and 1/4
// after the division).
public float3 environmentIrradiance(LightFrame L, float3 n)
{
    float y[9];
    shBasis(n, y);
    const float band[9] = {1.0, 2.0 / 3.0, 2.0 / 3.0, 2.0 / 3.0, 0.25, 0.25, 0.25, 0.25, 0.25};
    float3 e = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 9; ++i)
        e += g_textures2D[L.environment.z].Load(int3(i, 0, 0)).rgb * (band[i] * y[i]);
    return max(e, 0.0);
}

// The prefiltered environment along `r` for perceptual roughness `roughness`.
public float3 environmentSpecular(LightFrame L, float3 r, float roughness)
{
    const float mip = roughness * float(L.environment.y - 1);
    return g_texturesCube[L.environment.x].SampleLevel(g_samplers[L.params.x], r, mip).rgb;
}

// Karis's split-sum terms for `noV` and perceptual roughness: the specular reflectance is
// f0 * x + y.
public float2 dfg(LightFrame L, float noV, float roughness)
{
    return g_textures2D[L.environment.w].SampleLevel(g_samplers[L.params.x], float2(noV, roughness), 0.0).rg;
}

public float distributionGgx(float noH, float a)
{
    const float a2 = a * a;
    const float d = (noH * a2 - noH) * noH + 1.0;
    return a2 / (kPi * d * d);
}

// The height-correlated Smith visibility term, G / (4 NoL NoV).
public float visibilitySmithGgx(float noV, float noL, float a)
{
    const float a2 = a * a;
    const float gv = noL * sqrt(noV * noV * (1.0 - a2) + a2);
    const float gl = noV * sqrt(noL * noL * (1.0 - a2) + a2);
    return 0.5 / (gv + gl);
}

public float3 fresnelSchlick(float3 f0, float voH)
{
    const float f = pow(1.0 - voH, 5.0);
    return f0 + (1.0 - f0) * f;
}

// How much of the environment's reflection along `r` the surface's geometry leaves visible, for the
// geometric normal `geometric` (Russell 2015): a normal map can bend the reflection below the
// surface, where the surface itself hides the environment. 1 at and above the horizon, fading to 0
// as `r` goes under it.
static const float kHorizonFade = 1.3;
public float horizonOcclusion(float3 r, float3 geometric)
{
    const float h = saturate(1.0 + kHorizonFade * dot(r, geometric));
    return h * h;
}

// Specular occlusion from ambient occlusion (Lagarde and de Rousiers 2014), for linear roughness
// `a`.
public float specularOcclusion(float noV, float occlusion, float a)
{
    return saturate(pow(noV + occlusion, exp2(-16.0 * a - 1.0)) - 1.0 + occlusion);
}

// What the lighting needs besides the surface: the shadow input scales the sun (1 lit, 0 shadowed);
// the irradiance is diffuse light computed ahead of time (lux, linear RGB), added as a Lambert term.
public struct LightInputs
{
    public float shadow;
    public float3 irradiance;
};

// The radiance `s` reflects towards the camera at `cameraPosition` from the point `position`,
// pre-exposed (luminance times L.exposure.x). Ignores s.alpha and s.clipped; the caller blends or
// discards.
public float3 shade(LightFrame L, SurfaceInputs s, float3 position, float3 cameraPosition, LightInputs li)
{
    const float3 n = s.normal;
    // The diffuse terms' normal: the volume normal where the surface has one.
    const bool volume = any(s.volumeNormal != 0.0);
    const float3 nd = volume ? s.volumeNormal : n;
    const float3 v = normalize(cameraPosition - position);
    const float noV = clamp(dot(n, v), 1e-4, 1.0);
    const float roughness = clamp(s.roughness, kMinRoughness, 1.0);
    const float a = roughness * roughness;
    const float3 f0 = lerp(float3(s.reflectance, s.reflectance, s.reflectance), s.baseColour, s.metalness);
    const float3 diffuseColour = s.baseColour * (1.0 - s.metalness);

    // The single-scattering directional albedo from the table, and the multiple-scattering terms.
    float2 ab = float2(1.0, 0.0);
    if (L.params.y == kEnvironmentReady)
        ab = dfg(L, noV, roughness);
    const float3 fssEss = f0 * ab.x + ab.y;
    const float ess = ab.x + ab.y;
    const float ems = 1.0 - ess;
    const float3 fAvg = f0 + (1.0 - f0) / 21.0;
    const float3 fmsEms = ems * fssEss * fAvg / (1.0 - fAvg * ems);

    float3 colour = float3(0.0, 0.0, 0.0);

    // The sun. The specular lobe gets back the energy multiple scattering would add (Kulla and
    // Conty's compensation, as Filament applies it).
    if (L.sunDirection.w > 0.0 && li.shadow > 0.0)
    {
        const float3 l = -L.sunDirection.xyz;
        const float noL = saturate(dot(n, l));
        float3 sun = diffuseColour / kPi * saturate(dot(nd, l));
        if (noL > 0.0)
        {
            const float3 h = normalize(v + l);
            const float noH = saturate(dot(n, h));
            const float voH = saturate(dot(v, h));
            sun += distributionGgx(noH, a) * visibilitySmithGgx(noV, noL, a) * fresnelSchlick(f0, voH) *
                   (1.0 + f0 * (1.0 / max(ess, 1e-4) - 1.0)) * (noL * s.specularOcclusion);
        }
        colour += sun * L.sunIlluminance.rgb * li.shadow;
    }

    // The environment.
    if (L.params.y == kEnvironmentReady)
    {
        // The reflection leans towards the normal as the lobe widens (its dominant direction).
        const float3 r = normalize(lerp(reflect(-v, n), n, a * a));
        const float3 irradiance = environmentIrradiance(L, n);
        const float3 specular = fssEss * environmentSpecular(L, r, roughness) + fmsEms * irradiance;
        const float3 diffuseIrradiance = volume ? environmentIrradiance(L, nd) : irradiance;
        const float3 diffuse = diffuseColour * (1.0 - fssEss - fmsEms) * diffuseIrradiance;
        const float so = specularOcclusion(noV, s.occlusion, a) * horizonOcclusion(r, s.geometricNormal) *
                         s.specularOcclusion;
        colour += (diffuse * s.occlusion + specular * so) * L.exposure.z;
    }

    // Diffuse transmission (M5.4): the light arriving at the back face, a Lambert term about the
    // reversed normal, leaves the front times the transmission. Baked light is not transmitted.
    if (any(s.transmission > 0.0))
    {
        const float3 back = -nd;
        if (L.sunDirection.w > 0.0 && li.shadow > 0.0)
            colour += s.transmission / kPi * L.sunIlluminance.rgb * (saturate(dot(back, -L.sunDirection.xyz)) * li.shadow);
        if (L.params.y == kEnvironmentReady)
            colour += s.transmission * environmentIrradiance(L, back) * (s.occlusion * L.exposure.z);
    }

    // Light computed ahead of time, diffuse only.
    colour += diffuseColour / kPi * li.irradiance;
    return colour * L.exposure.x;
}

// Point and spot lights (M6.7, Shaders/locallight.slang): the sun's model, Lambert diffuse and the
// GGX lobe with its multiple-scattering compensation, lit from a sphere of `radius` at `toLight`
// (from the shaded point to the sphere's centre). The specular takes the sphere's representative
// point (Karis 2013: the point of the sphere nearest the reflected ray, with its lobe widened by the
// sphere's size and normalised back); the diffuse takes the centre. What a surface needs for every
// light is prepared once (preparePoint).
public struct PointShading
{
    public float3 n;
    public float3 nd;  // the diffuse terms' normal (the volume normal where there is one)
    public float3 v;
    public float3 r;   // the reflected view
    public float noV;
    public float a;
    public float3 f0;
    public float3 diffuseColour;
    public float3 compensation;  // the multiple-scattering energy the lobe gets back
};

public PointShading preparePoint(LightFrame L, SurfaceInputs s, float3 position, float3 cameraPosition)
{
    PointShading p;
    p.n = s.normal;
    p.nd = any(s.volumeNormal != 0.0) ? s.volumeNormal : s.normal;
    p.v = normalize(cameraPosition - position);
    p.noV = clamp(dot(p.n, p.v), 1e-4, 1.0);
    p.r = reflect(-p.v, p.n);
    const float roughness = clamp(s.roughness, kMinRoughness, 1.0);
    p.a = roughness * roughness;
    p.f0 = lerp(float3(s.reflectance, s.reflectance, s.reflectance), s.baseColour, s.metalness);
    p.diffuseColour = s.baseColour * (1.0 - s.metalness);
    float2 ab = float2(1.0, 0.0);
    if (L.params.y == kEnvironmentReady)
        ab = dfg(L, p.noV, roughness);
    p.compensation = 1.0 + p.f0 * (1.0 / max(ab.x + ab.y, 1e-4) - 1.0);
    return p;
}

// The radiance (not pre-exposed) reflected towards the camera from a light of illuminance
// `illuminance` (lux on a surface facing it, shadow and falloff applied) whose sphere of `radius`
// lies at `toLight` from the point, `distance` its length.
public float3 shadePoint(PointShading p, SurfaceInputs s, float3 toLight, float distance, float radius,
                         float3 illuminance)
{
    const float3 l = toLight / max(distance, 1e-4);
    float3 colour = p.diffuseColour / kPi * saturate(dot(p.nd, l));
    // The representative point and the lobe's normalisation.
    const float3 centreToRay = dot(toLight, p.r) * p.r - toLight;
    const float3 closest = toLight + centreToRay * saturate(radius / max(length(centreToRay), 1e-4));
    const float3 ls = normalize(closest);
    const float noL = saturate(dot(p.n, ls));
    if (noL > 0.0 && saturate(dot(p.n, l)) > 0.0)
    {
        const float3 h = normalize(p.v + ls);
        const float noH = saturate(dot(p.n, h));
        const float voH = saturate(dot(p.v, h));
        const float widened = saturate(p.a + radius / (2.0 * max(distance, 1e-4)));
        const float normalise = (p.a / widened) * (p.a / widened);
        colour += distributionGgx(noH, p.a) * visibilitySmithGgx(p.noV, noL, p.a) * fresnelSchlick(p.f0, voH) *
                  p.compensation * (noL * s.specularOcclusion * normalise);
    }
    // Diffuse transmission on the back face, as the sun's.
    if (any(s.transmission > 0.0))
        colour += s.transmission / kPi * saturate(dot(-p.nd, l));
    return colour * illuminance;
}
