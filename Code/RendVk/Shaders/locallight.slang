// rend-rewrite M6.7: the local lights (Lights/Lights.h) at a surface point. Imported by frame.slang,
// which hands every receiver the walk (localLightsShade), and by meshscene.slang, whose local views'
// vertex stage places casters in a face's slot (localFaceClip); no entry points of its own.
//
// A point finds its lights through the scene camera's froxel grid (LocalLightFrame::cellFromWorld),
// whatever view draws it, and walks them in the list's order. Each light: inverse-square falloff from
// its sphere (bounded by the sphere's radius near the source), windowed smoothly to zero at its range;
// a smooth spot cone; its shadow; then lighting.slang's sphere-light model. A baked-fallback light is
// weighted by the point's fade (localBakedFade), the baked light by its complement.
//
// The shadow: the face the point lies in (the major axis of its direction from the light for a cube,
// the one face of a spot), the point moved along its normal by a share of a texel at its distance
// first; every tap away from it compares against the receiver's plane there (shadowfilter.slang).
// Its penumbra takes the light's size, as the sun's (shadow.slang): a blocker search of 8 gathers of
// 2 by 2 texels over the widest penumbra an occluder within the search distance can cast gives the
// occluders' mean distance from the light (no occluder: lit; all of them: shadowed), and 12
// comparison taps filter over the penumbra they cast, kept within the search and the guard band;
// where even the widest penumbra is under two texels the search is skipped. Both turn Vogel discs of
// taps. Native (README, Rules).
// Design: docs/subsystems/renderer/ (M6.7).
module locallight;

import bindless;
import froxel;
import material;
import lighting;
import shadowfilter;

#include "Lights/Blocks.h"

// The blocker search's gathers (2 by 2 texels each, on kShadowDisc8) and the filter's comparisons
// (on kShadowDisc12).
static const uint kLocalSearchTaps = 8;
static const uint kLocalFilterTaps = 12;
// How far from its receiver an occluder is searched for, metres.
static const float kLocalSearchDistance = 4.0;
// The filter's smallest radius, texels.
static const float kLocalMinFilter = 1.0;
// The steepest receiver plane the taps follow, metres along the light's view per metre across it.
static const float kLocalMaxSlope = 4.0;

public LocalFace loadLocalFace(uint buffer, uint offset, uint face)
{
    return g_buffers[buffer].Load<LocalFace>(offset + face * 112);
}

public float4 localFaceClip(LocalFace face, float3 world)
{
    const float4 p = float4(world, 1.0);
    return float4(dot(p, face.toClip[0]), dot(p, face.toClip[1]), dot(p, face.toClip[2]), dot(p, face.toClip[3]));
}

// The point's cell in the scene camera's grid.
FroxelCell localCell(LocalLightFrame ll, float3 world)
{
    const float4 p = float4(world, 1.0);
    const float4 clip = float4(dot(p, ll.cellFromWorld[0]), dot(p, ll.cellFromWorld[1]), dot(p, ll.cellFromWorld[2]),
                               dot(p, ll.cellFromWorld[3]));
    const float2 size = float2(ll.camera.w, asfloat(ll.samplers.z));
    const float2 pixel = clip.w > 1e-4 ? (clip.xy / clip.w * 0.5 + 0.5) * size : size * 0.5;
    return froxelCell(ll.grid, pixel, dot(p, ll.depthRow));
}

// The share of the baked light a point keeps (1 beyond the fade distance; 0 where the baked-fallback
// lights light it at runtime), and so 1 minus the weight of those lights.
public float localBakedFade(LocalLightFrame ll, float3 world)
{
    if (ll.list.buffers.x == 0)
        return 1.0;
    const float d = length(world - ll.camera.xyz);
    return 1.0 - saturate((ll.fade.x - d) / max(ll.fade.y, 1e-3));
}

// The face of light `l` that holds the direction `d` from the light.
uint localFaceIndex(LocalLight l, float3 d)
{
    if (l.shape.w < 6)
        return l.shape.z;
    const float3 a = abs(d);
    uint axis = a.x >= a.y && a.x >= a.z ? 0u : (a.y >= a.z ? 1u : 2u);
    const float component = axis == 0 ? d.x : (axis == 1 ? d.y : d.z);
    return l.shape.z + axis * 2 + (component < 0.0 ? 1u : 0u);
}

// The share of light `l` reaching `world` (geometric normal `normal`) past its casters; `turn`
// (shadowTurn) turns the taps. `taps` false: one comparison, no offset (particles).
float localShadow(LocalLightFrame ll, LocalLight l, float3 world, float3 normal, float2x2 turn, bool taps)
{
    if (l.shape.w == 0)
        return 1.0;
    const LocalFace face = loadLocalFace(ll.refs.x, ll.refs.y + kLocalFacesBytes, localFaceIndex(l, world - l.position.xyz));
    const float tanHalf = face.params.z;
    const float side = face.params.w;
    // A texel's side at the receiver's distance along the face.
    const float along = localFaceClip(face, world).w;
    if (along <= face.params.x)
        return 1.0;
    const float texel = 2.0 * along * tanHalf / side;
    const float3 moved = taps ? world + normal * (ll.fade.w * texel) : world;
    const float4 clip = localFaceClip(face, moved);
    if (clip.w <= face.params.x)
        return 1.0;
    const float2 ndc = clip.xy / clip.w;
    if (any(abs(ndc) > 1.0))
        return 1.0;
    const float2 uv = ndc * face.slot.xy + face.slot.zw;
    const float depth = clip.z / clip.w;
    const uint atlas = face.refs.x == 0 ? ll.refs.z : ll.refs.w;
    if (!taps)
        return g_textures2D[atlas].SampleCmpLevelZero(g_compareSamplers[ll.samplers.x], uv, depth);

    // Reverse-Z: depth = A / z + B.
    const float n = face.params.x, F = face.params.y;
    const float A = n * F / (F - n);
    const float B = -n / (F - n);
    const float uvPerTexel = 2.0 * face.slot.x / side;
    // A metre along the view, in depth, at the receiver.
    const float depthPerMetre = A / (clip.w * clip.w);
    // The receiver plane's slope in the atlas: the gradients of u, v and depth at the receiver (times
    // its w), the limit in depth per uv.
    const float3 r3 = face.toClip[3].xyz;
    const float2 slope = receiverSlope((face.toClip[0].xyz - ndc.x * r3) * face.slot.x,
                                       (face.toClip[1].xyz - ndc.y * r3) * face.slot.y, face.toClip[2].xyz - depth * r3,
                                       normal, kLocalMaxSlope * depthPerMetre * texel / uvPerTexel);
    const float radius = l.intensity.w;
    float filter = kLocalMinFilter;
    // The widest penumbra: an occluder at the search distance from the receiver.
    const float nearest = max(clip.w - kLocalSearchDistance, n);
    const float widest = radius * (clip.w - nearest) / nearest / texel;
    if (widest > 2.0)
    {
        const float searchTexels = min(widest, ll.fade.z);
        // An occluder is nearer the light than the receiver's plane by more than a texel's depth and
        // the plane's rise over a texel each way (a gather's texels lie up to one from its tap).
        const float margin = depthPerMetre * texel + uvPerTexel * (abs(slope.x) + abs(slope.y));
        float sum = 0.0;
        float found = 0.0;
        [loop]
        for (uint k = 0; k < kLocalSearchTaps; ++k)
        {
            const float2 offset = mul(turn, kShadowDisc8[k]) * (searchTexels * uvPerTexel);
            const float4 d = g_textures2D[atlas].GatherRed(g_samplers[ll.samplers.y], uv + offset);
            const float4 hit = step(depth + dot(slope, offset) + margin, d);
            // Each occluder's distance from the light, metres (averaged as distances, not depths).
            sum += dot(hit, A / max(d - B, 1e-6));
            found += dot(hit, float4(1.0, 1.0, 1.0, 1.0));
        }
        if (found == 0.0)
            return 1.0;
        if (found == 4.0 * float(kLocalSearchTaps))
            return 0.0;
        const float blocker = sum / found;
        filter = clamp(radius * (clip.w - blocker) / max(blocker, n) / texel, kLocalMinFilter, searchTexels);
    }
    float lit = 0.0;
    [loop]
    for (uint k = 0; k < kLocalFilterTaps; ++k)
    {
        const float2 offset = mul(turn, kShadowDisc12[k]) * (filter * uvPerTexel);
        lit += g_textures2D[atlas].SampleCmpLevelZero(g_compareSamplers[ll.samplers.x], uv + offset,
                                                      depth + dot(slope, offset));
    }
    return lit / float(kLocalFilterTaps);
}

// Light `l`'s illuminance at `world`, lux on a surface facing it, without its shadow: the falloff,
// the window and the cone. `toLight` and `distance` are filled in.
public float3 localIlluminance(LocalLight l, float3 world, out float3 toLight, out float distance)
{
    toLight = l.position.xyz - world;
    const float d2 = dot(toLight, toLight);
    distance = sqrt(d2);
    const float range = l.position.w;
    if (distance >= range)
        return float3(0.0, 0.0, 0.0);
    const float radius = l.intensity.w;
    const float x = d2 / (range * range);
    const float window = saturate(1.0 - x * x);
    float e = window * window / max(d2, radius * radius);
    if ((l.shape.y & kLocalLightSpot) != 0)
    {
        const float c = dot(-toLight / max(distance, 1e-4), l.spot.xyz);
        const float t = saturate((c - l.spot.w) / max(asfloat(l.shape.x) - l.spot.w, 1e-4));
        e *= t * t;
    }
    return l.intensity.rgb * e;
}

public LocalLight loadLocalLight(LocalLightFrame ll, uint index)
{
    return g_buffers[ll.refs.x].Load<LocalLight>(ll.refs.y + index * 64);
}

// The radiance the local lights reflect from surface `s` at `world` towards the camera at `camera`,
// pre-exposed; `noise` in [0, 1) turns the shadows' taps.
public float3 localLightsShade(LocalLightFrame ll, LightFrame L, SurfaceInputs s, float3 world, float3 camera,
                               float noise)
{
    if (ll.list.buffers.x == 0)
        return float3(0.0, 0.0, 0.0);
    const FroxelCell cell = localCell(ll, world);
    const uint words = froxelWords(ll.list);
    // Nothing is prepared for a point whose cell holds no light.
    uint any = 0;
    for (uint w = 0; w < words; ++w)
        any |= froxelBits(ll.list, cell, w);
    if (any == 0)
        return float3(0.0, 0.0, 0.0);
    const PointShading p = preparePoint(L, s, world, camera);
    const float bakedWeight = 1.0 - localBakedFade(ll, world);
    const float2x2 turn = shadowTurn(noise);
    float3 colour = float3(0.0, 0.0, 0.0);
    for (uint w = 0; w < words; ++w)
    {
        uint bits = froxelBits(ll.list, cell, w);
        while (bits != 0)
        {
            const uint index = w * 32 + firstbitlow(bits);
            bits &= bits - 1;
            const LocalLight l = loadLocalLight(ll, index);
            const float weight = (l.shape.y & kLocalLightBakedFallback) != 0 ? bakedWeight : 1.0;
            if (weight <= 0.0)
                continue;
            float3 toLight;
            float distance;
            const float3 e = localIlluminance(l, world, toLight, distance);
            if (all(e <= 0.0))
                continue;
            // Facing away from the light, nothing is lit (a thin surface's back face is its own).
            if (dot(s.geometricNormal, toLight) <= 0.0 && all(s.transmission <= 0.0))
                continue;
            const float shadow = localShadow(ll, l, world, s.geometricNormal, turn, true);
            if (shadow <= 0.0)
                continue;
            colour += shadePoint(p, s, toLight, distance, l.intensity.w, e * (shadow * weight));
        }
    }
    return colour * L.exposure.x;
}

// The local lights' illuminance at a point without a surface (a particle's corner), lux on a surface
// facing each light with normal `normal` weighted as Lambert's cosine, one shadow comparison each.
// Not pre-exposed.
public float3 localLightsAt(LocalLightFrame ll, float3 world, float3 normal)
{
    if (ll.list.buffers.x == 0)
        return float3(0.0, 0.0, 0.0);
    const FroxelCell cell = localCell(ll, world);
    const uint words = froxelWords(ll.list);
    const float bakedWeight = 1.0 - localBakedFade(ll, world);
    float3 light = float3(0.0, 0.0, 0.0);
    for (uint w = 0; w < words; ++w)
    {
        uint bits = froxelBits(ll.list, cell, w);
        while (bits != 0)
        {
            const uint index = w * 32 + firstbitlow(bits);
            bits &= bits - 1;
            const LocalLight l = loadLocalLight(ll, index);
            const float weight = (l.shape.y & kLocalLightBakedFallback) != 0 ? bakedWeight : 1.0;
            if (weight <= 0.0)
                continue;
            float3 toLight;
            float distance;
            const float3 e = localIlluminance(l, world, toLight, distance);
            if (all(e <= 0.0))
                continue;
            const float facing = saturate(dot(normal, toLight / max(distance, 1e-4)));
            light += e * (facing * weight * localShadow(ll, l, world, normal, shadowTurn(0.0), false));
        }
    }
    return light;
}

// The debug tint (kLocalDebugCells): the lights the point's cell holds, from grey for none through
// blue and green to red for 16 or more.
public float3 localCellTint(LocalLightFrame ll, float3 world)
{
    uint count = 0;
    if (ll.list.buffers.x != 0)
    {
        const FroxelCell cell = localCell(ll, world);
        const uint words = froxelWords(ll.list);
        for (uint w = 0; w < words; ++w)
            count += countbits(froxelBits(ll.list, cell, w));
    }
    if (count == 0)
        return float3(0.5, 0.5, 0.5);
    const float t = saturate(float(count) / 16.0);
    return t < 0.5 ? lerp(float3(0.2, 0.3, 1.0), float3(0.2, 1.0, 0.3), t * 2.0)
                   : lerp(float3(0.2, 1.0, 0.3), float3(1.0, 0.2, 0.2), t * 2.0 - 1.0);
}
