// rend-rewrite M6.8: the fog (Fog/Fog.h): an exponential height fog that starts at a distance from
// the viewer, with its colour and a lobe of the sun's colour, and the range's window that ends the
// view in full fog. The frame's air (frame.slang) applies it to every forward surface and the water;
// the sky (sky.slang) takes it in a band above the horizon.
module fog;

#include "Fog/Blocks.h"

// exp() arguments are kept within this, so no term overflows a float.
static const float kFogExponentLimit = 80.0;

// Whether the block holds any fog or range.
public bool fogActive(FogFrame g)
{
    return g.medium.x > 0.0 || g.colour.w > 0.0;
}

// The fog's optical depth along the ray from a viewer at height `eyeY` in the unit direction whose
// y is `dirY`, from the fog's start to `distance`: the extinction exp(-falloff (y - reference))
// integrated in closed form along the ray.
float fogOpticalDepth(FogFrame g, float eyeY, float dirY, float distance)
{
    const float start = min(g.medium.y, distance);
    const float length = distance - start;
    if (g.medium.x <= 0.0 || length <= 0.0)
        return 0.0;
    const float k = g.medium.w;
    const float startY = eyeY + dirY * start;
    const float density = g.medium.x * exp(clamp(-k * (startY - g.medium.z), -kFogExponentLimit, kFogExponentLimit));
    // The integral of exp(-k dirY t) over t from 0 to length, divided by length.
    const float b = clamp(k * dirY * length, -kFogExponentLimit, kFogExponentLimit);
    const float mean = abs(b) > 1e-4 ? (1.0 - exp(-b)) / b : 1.0 - 0.5 * b;
    return density * length * mean;
}

// The share of a surface's light at `world` that reaches a viewer at `eye` through the fog, with the
// range's window: 1 without fog, 0 at the range.
public float fogTransmittance(FogFrame g, float3 eye, float3 world)
{
    const float3 ray = world - eye;
    const float distance = length(ray);
    if (distance <= 0.0)
        return 1.0;
    float t = exp(-fogOpticalDepth(g, eye.y, ray.y / distance, distance));
    const float range = g.colour.w;
    if (range > 0.0)
        t *= 1.0 - smoothstep(range * g.window.x, range, distance);
    return t;
}

// The unit direction from `eye` to `world`, any unit direction where they meet.
public float3 fogDirection(float3 eye, float3 world)
{
    const float3 ray = world - eye;
    const float d = length(ray);
    return d > 1e-4 ? ray / d : float3(0.0, 0.0, 1.0);
}

// The light the fog sends towards the viewer along the unit direction `dir` (from the viewer), where
// it is opaque: its colour and the sun's lobe, in the environment's units.
public float3 fogLight(FogFrame g, float3 dir)
{
    const float towardsSun = saturate(dot(dir, g.sunDirection.xyz));
    return g.colour.rgb + g.sun.rgb * pow(towardsSun, g.sun.w);
}

// A surface's premultiplied colour seen through the fog from `eye`: its light times the transmittance
// plus the fog's light, scaled by `scale` into the surface's units, times what is left and its alpha,
// so blended and additive draws take it alike.
public float4 fogSurface(FogFrame g, float3 eye, float3 world, float4 premultiplied, float scale)
{
    if (!fogActive(g))
        return premultiplied;
    const float t = fogTransmittance(g, eye, world);
    const float3 light = fogLight(g, fogDirection(eye, world)) * scale;
    return float4(premultiplied.rgb * t + light * ((1.0 - t) * premultiplied.a), premultiplied.a);
}

// The sky's colour (in the environment's units) in the unit direction `dir` from the viewer: full fog
// at the horizon and below it, easing to the sky's own colour over window.y of elevation above it, so
// the range's end meets the sky without a line and the sky above keeps its clouds, as retail's does.
public float3 fogSky(FogFrame g, float3 dir, float3 colour)
{
    if (!fogActive(g))
        return colour;
    const float t = fogSkyTransmittance(g, dir);
    return colour * t + fogLight(g, dir) * (1.0 - t);
}

// The share of what lies at infinity in the unit direction `dir` that the sky's band lets through
// (fogSky): 0 at the horizon and below it, 1 above the band; 1 without fog. Since M6.9, for the glare
// sprites at infinity (glare.slang).
public float fogSkyTransmittance(FogFrame g, float3 dir)
{
    if (!fogActive(g))
        return 1.0;
    return smoothstep(0.0, max(g.window.y, 1e-4), dir.y);
}
