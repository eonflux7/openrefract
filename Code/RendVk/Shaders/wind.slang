// rend-rewrite M5.4: the wind's shader side (Wind/Wind.h): how a vertex with wind weights moves.
// Imported by frame.slang (the frame constants carry the wind) and meshscene.slang (which bends the
// vertices); no entry points of its own. Native (README, Rules).
//
// Two layers (M5 decision 13):
// - the bend: the vertex moves along the wind by bend * strength * gust * (1 + sway * sin(2 pi
//   swayFrequency t + phase)) metres and is then pulled back to its distance from the instance's
//   origin, so a plant leans about its base without stretching;
// - the flutter: it moves along its normal by flutter * strength * gust * sin(2 pi flutterFrequency
//   t + a phase that varies over the plant).
// The gust is 1 + gustStrength * (2 n - 1), n a smooth value noise over the world's x and z with
// cells gustSize metres wide, travelling with the wind at gustSpeed, so gusts sweep across grass and
// trees alike. The phase is the instance's, so neighbouring plants do not sway in step.
module wind;

#include "Wind/Blocks.h"

static const float kTwoPi = 6.28318530718;

float hash2(float2 cell)
{
    return frac(sin(dot(cell, float2(127.1, 311.7))) * 43758.5453);
}

// Smooth value noise in [0, 1].
float valueNoise(float2 x)
{
    const float2 i = floor(x);
    const float2 f = x - i;
    const float2 u = f * f * (3.0 - 2.0 * f);
    const float a = hash2(i);
    const float b = hash2(i + float2(1.0, 0.0));
    const float c = hash2(i + float2(0.0, 1.0));
    const float d = hash2(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// The gust factor at world position `world`.
public float windGust(WindState w, float3 world)
{
    const float2 along = w.direction.xy * (w.gust.z * w.direction.w);
    return 1.0 + w.gust.x * (2.0 * valueNoise((world.xz - along) / w.gust.y) - 1.0);
}

// An instance's phase in radians, from its origin's place on the ground to the centimetre (since
// M5.6: a transient stream's rows change from frame to frame, its plants' places do not).
public float windPhase(float3 origin)
{
    const int2 cm = int2(floor(origin.xz * 100.0));
    uint h = uint(cm.x) * 747796405u + uint(cm.y) * 2891336453u + 1013904223u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    return float(h & 0xFFFF) * (kTwoPi / 65536.0);
}

// `world` moved by the wind `w`: a vertex at `world` with normal `normal` (unit length) of an
// instance whose origin is `origin`, with bend and flutter weights `bend` and `flutter` (metres per
// unit of strength) and phase `phase`.
public float3 windDisplace(WindState w, float3 world, float3 origin, float3 normal, float bend, float flutter, float phase)
{
    if (w.direction.z == 0.0 || (bend == 0.0 && flutter == 0.0))
        return world;
    const float t = w.direction.w;
    const float push = w.direction.z * windGust(w, world);
    const float3 along = float3(w.direction.x, 0.0, w.direction.y);

    float3 r = world - origin;
    const float length2 = dot(r, r);
    r += along * (bend * push * (1.0 + w.motion.x * sin(kTwoPi * w.motion.y * t + phase)));
    const float moved2 = dot(r, r);
    if (length2 > 0.0 && moved2 > 0.0)
        r *= sqrt(length2 / moved2);

    const float local = dot(world, float3(0.9, 1.3, 0.7));
    const float shake = flutter * push * sin(kTwoPi * w.motion.z * t + phase * 3.7 + local);
    return origin + r + normal * shake;
}
