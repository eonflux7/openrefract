// rend-rewrite M6.6 and M6.7: what the sun's (shadow.slang) and the local lights' (locallight.slang)
// shadow filters share: the taps' disc, its turn and the receiver plane's depth slope. Imported by
// both; no entry points of its own.
//
// The taps lie on Vogel's golden-angle spiral, evenly spread over the unit disc for any count and
// never outside it; a per-pixel turn of the whole disc hides the pattern (temporal anti-aliasing
// resolves it). Every tap compares against the receiver's plane at its own place rather than the
// depth at the centre, so a sloped surface does not shadow itself across a wide filter. Native
// (README, Rules). Design: docs/subsystems/renderer/ (M6.6, M6.7).
module shadowfilter;

// The taps' discs of 8, 12 and 16 taps: tap k of n at radius sqrt((k + 0.5) / n) and angle k times
// the golden angle (2.39996323 radians). Tables rather than the formula, so a tap loop that is not
// unrolled reads them instead of computing a root and a sine per tap.
public static const float2 kShadowDisc8[8] = {
    float2(0.25000000, 0.00000000), float2(-0.31929009, 0.29249588), float2(0.04887247, -0.55687654),
    float2(0.40244448, 0.52491756), float2(-0.73853511, -0.13063646), float2(0.69960493, -0.44503139),
    float2(-0.23400416, 0.87048380), float2(-0.44627131, -0.85926825)};
public static const float2 kShadowDisc12[12] = {
    float2(0.20412415, 0.00000000), float2(-0.26069927, 0.23882188), float2(0.03990420, -0.45468779),
    float2(0.32859454, 0.42859339), float2(-0.60301140, -0.10666423), float2(0.57122504, -0.36336661),
    float2(-0.19106360, 0.71074705), float2(-0.36437900, -0.70158959), float2(0.79055667, 0.28871003),
    float2(-0.82244249, 0.33949230), float2(0.39647163, -0.84723683), float2(0.29298244, 0.93407421)};
public static const float2 kShadowDisc16[16] = {
    float2(0.17677670, 0.00000000), float2(-0.22577219, 0.20682582), float2(0.03455805, -0.39377118),
    float2(0.28457122, 0.37117276), float2(-0.52222319, -0.09237393), float2(0.49469539, -0.31468471),
    float2(-0.16546593, 0.61552500), float2(-0.31556147, -0.60759440), float2(0.68464216, 0.25003022),
    float2(-0.71225609, 0.29400896), float2(0.34335450, -0.73372862), float2(0.25373024, 0.80893199),
    float2(-0.76474589, -0.44318588), float2(0.89713398, -0.19723239), float2(-0.54750691, 0.77877223),
    float2(-0.12648677, -0.97608970)};

// The taps' turn for `noise` in [0, 1): that share of a circle.
public float2x2 shadowTurn(float noise)
{
    float s, c;
    sincos(noise * 6.2831853, s, c);
    return float2x2(c, -s, s, c);
}

// The receiver plane's depth slope in a shadow map: how much the map's depth changes per unit of its
// u and v across a surface with normal `normal`, where `du`, `dv` and `dz` are the gradients of u, v
// and depth with respect to the world position at the receiver (any common scale). The slope's length
// is kept within `limit`, so a surface seen edge-on from the light takes a finite one. Zero for a zero
// normal.
public float2 receiverSlope(float3 du, float3 dv, float3 dz, float3 normal, float limit)
{
    // The plane's normal in the map's space (u, v, depth): the cofactors of the gradients times the
    // world normal.
    const float3 m = float3(dot(cross(dv, dz), normal), dot(cross(dz, du), normal), dot(cross(du, dv), normal));
    const float across = length(m.xy);
    if (across <= 0.0)
        return float2(0.0, 0.0);
    if (across <= abs(m.z) * limit)
        return -m.xy / m.z;
    return -m.xy * ((m.z < 0.0 ? -limit : limit) / across);
}
