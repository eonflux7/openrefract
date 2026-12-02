// rend-rewrite M6.10: the picture after the scene (Post/Post.h): the bloom chain, the tonemap with the
// concussion and the look, and the camera feed. Native (README, Rules).
import bindless;

// Post.cpp, Push.
struct Push
{
    uint source;
    uint bloom;
    uint blur;
    uint sampler;
    float4 texel;   // xy: one texel of `source` in its uv; zw: the target's size in pixels
    float4 effect;  // tonemap: bloom share, concussion, seconds, 1 / levels; feed: strength, noise, seconds, frame
    float4 feed;    // feed: bands, roll, tear, floor
    float4 tint;    // feed: rgb
    float4 look;    // tonemap: slope, offset, power, saturation
};

[[vk::push_constant]] ConstantBuffer<Push> push;

static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);

struct FullscreenOut
{
    float4 position : SV_Position;
};

// One triangle that covers the target.
[shader("vertex")]
FullscreenOut fullscreenVs(uint id : SV_VertexID)
{
    const float2 uv = float2((id << 1) & 2, id & 2);
    FullscreenOut o;
    o.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

float3 sampleSource(uint texture, float2 uv)
{
    return g_textures2D[texture].SampleLevel(g_samplers[push.sampler], uv, 0).rgb;
}

// ------------------------------------------------------------------------------------- the bloom

// The 13-tap downsample (Jimenez 2014, "Next generation post processing in Call of Duty: Advanced
// Warfare"): five overlapping groups of four bilinear taps, the centre group weighted a half and the
// four corner groups an eighth each. With `weighted`, each group is weighted against its brightness
// (Karis), so a lone bright pixel cannot flicker through the whole chain.
float3 down13(float2 uv, bool weighted)
{
    const float2 t = push.texel.xy;
    const float3 a = sampleSource(push.source, uv + t * float2(-2, -2));
    const float3 b = sampleSource(push.source, uv + t * float2(0, -2));
    const float3 c = sampleSource(push.source, uv + t * float2(2, -2));
    const float3 d = sampleSource(push.source, uv + t * float2(-1, -1));
    const float3 e = sampleSource(push.source, uv + t * float2(1, -1));
    const float3 f = sampleSource(push.source, uv + t * float2(-2, 0));
    const float3 g = sampleSource(push.source, uv);
    const float3 h = sampleSource(push.source, uv + t * float2(2, 0));
    const float3 i = sampleSource(push.source, uv + t * float2(-1, 1));
    const float3 j = sampleSource(push.source, uv + t * float2(1, 1));
    const float3 k = sampleSource(push.source, uv + t * float2(-2, 2));
    const float3 l = sampleSource(push.source, uv + t * float2(0, 2));
    const float3 m = sampleSource(push.source, uv + t * float2(2, 2));
    float3 groups[5] = { (d + e + i + j) * 0.25, (a + b + f + g) * 0.25, (b + c + g + h) * 0.25,
                         (f + g + k + l) * 0.25, (g + h + l + m) * 0.25 };
    const float shares[5] = { 0.5, 0.125, 0.125, 0.125, 0.125 };
    float3 sum = 0.0;
    float total = 0.0;
    [unroll]
    for (int n = 0; n < 5; ++n)
    {
        const float w = shares[n] * (weighted ? 1.0 / (1.0 + dot(groups[n], kLuma)) : 1.0);
        sum += groups[n] * w;
        total += w;
    }
    return sum / total;
}

[shader("fragment")]
float4 downFirstPs(FullscreenOut i) : SV_Target0
{
    // Guard the chain against what a broken surface may leave in the scene.
    const float3 c = down13(i.position.xy / push.texel.zw, true);
    return float4(select(isfinite(c), min(c, 65000.0), 0.0), 1.0);
}

[shader("fragment")]
float4 downPs(FullscreenOut i) : SV_Target0
{
    return float4(down13(i.position.xy / push.texel.zw, false), 1.0);
}

// The level below, read with a 3x3 tent of its texels, added to this level by the blend.
[shader("fragment")]
float4 upPs(FullscreenOut i) : SV_Target0
{
    const float2 uv = i.position.xy / push.texel.zw;
    const float2 t = push.texel.xy;
    float3 s = sampleSource(push.source, uv) * 4.0;
    s += (sampleSource(push.source, uv + float2(-t.x, 0)) + sampleSource(push.source, uv + float2(t.x, 0)) +
          sampleSource(push.source, uv + float2(0, -t.y)) + sampleSource(push.source, uv + float2(0, t.y))) * 2.0;
    s += sampleSource(push.source, uv + float2(-t.x, -t.y)) + sampleSource(push.source, uv + float2(t.x, -t.y)) +
         sampleSource(push.source, uv + float2(-t.x, t.y)) + sampleSource(push.source, uv + float2(t.x, t.y));
    return float4(s / 16.0, 0.0);
}

// ------------------------------------------------------------------------------------ the tonemap

// The sRGB transfer function: linear to the gamma space the swapchain and the menu are in.
float3 linearToSrgb(float3 c)
{
    const float3 low = c * 12.92;
    const float3 high = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return select(c <= 0.0031308, low, high);
}

// AgX (Sobotka), in the polynomial fit of its default contrast curve (Wrensch 2023), with the look
// (an ASC CDL: slope, offset, power, then saturation) in the curve's space, as Blender's looks are:
// the scene's pre-exposed linear Rec. 709 values into linear display values.
float3 agx(float3 c, float4 look)
{
    // Into AgX's working space (the inset), as a log2 exposure range mapped to 0..1.
    const float3x3 inset = float3x3(float3(0.842479062253094, 0.0423282422610123, 0.0423756549057051),
                                    float3(0.0784335999999992, 0.878468636469772, 0.0784336),
                                    float3(0.0792237451477643, 0.0791661274605434, 0.879142973793104));
    const float3x3 outset = float3x3(float3(1.19687900512017, -0.0528968517574562, -0.0529716355144438),
                                     float3(-0.0980208811401368, 1.15190312990417, -0.0980434501171241),
                                     float3(-0.0990297440797205, -0.0989611768448433, 1.15107367264116));
    const float minEv = -12.47393;
    const float maxEv = 4.026069;
    float3 x = mul(max(c, 0.0), inset);
    x = clamp(log2(max(x, 1e-10)), minEv, maxEv);
    x = (x - minEv) / (maxEv - minEv);
    const float3 x2 = x * x;
    const float3 x4 = x2 * x2;
    x = 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
    // The look.
    x = pow(max(x * look.x + look.y, 0.0), look.z);
    const float luma = dot(x, kLuma);
    x = luma + look.w * (x - luma);
    // Back out of the working space, and from the curve's 2.2 power to linear display values.
    x = mul(x, outset);
    return pow(saturate(x), 2.2);
}

// The concussion on the light at `uv`, by `strength`: the blurred levels mixed in more towards the
// edges, a drifting double image, colour drained and a vignette.
float3 concussion(float3 c, float2 uv, float strength, float time)
{
    const float aspect = push.texel.z / push.texel.w;
    const float2 d = (uv - 0.5) * float2(aspect, 1.0);
    const float r = length(d) / length(float2(aspect, 1.0) * 0.5);  // 0 at the centre, 1 in a corner
    // The double image: a second copy, offset by up to 1.2 % of the height, wandering slowly.
    const float2 drift = float2(cos(time * 1.7), sin(time * 1.3) * 0.6) * 0.012 * strength;
    const float3 ghost = sampleSource(push.source, uv + drift * float2(1.0 / aspect, 1.0));
    c = lerp(c, ghost, 0.3 * strength);
    // The blur: the chain's second level holds every level below it, summed.
    const float3 blur = sampleSource(push.blur, uv) * (1.0 / (1.0 / push.effect.w - 1.0));
    c = lerp(c, blur, strength * lerp(0.25, 1.0, smoothstep(0.15, 0.9, r)));
    // Colour drained, the edges darkened.
    c = lerp(c, dot(c, kLuma), 0.6 * strength);
    return c * (1.0 - 0.55 * strength * smoothstep(0.2, 1.1, r));
}

[shader("fragment")]
float4 tonemapPs(FullscreenOut i) : SV_Target0
{
    // The scene and the swapchain are the same size: each pixel reads its own texel.
    float3 c = g_textures2D[push.source].Load(int3(int2(i.position.xy), 0)).rgb;
    const float2 uv = i.position.xy * push.texel.xy;
    if (push.effect.x > 0.0)
    {
        // The top level holds every level, summed: their mean is the bloom.
        const float3 bloom = sampleSource(push.bloom, uv) * push.effect.w;
        c = lerp(c, bloom, push.effect.x);
    }
    if (push.effect.y > 0.0)
        c = concussion(c, uv, push.effect.y, push.effect.z);
    return float4(linearToSrgb(agx(c, push.look)), 1.0);
}

// -------------------------------------------------------------------------------- the camera feed

// A hash of two integers into 0..1 (PCG-based).
float hash(uint2 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * 1664525u;
    v.y += v.x * 1664525u;
    v ^= v >> 16u;
    v.x += v.y * 1664525u;
    v.y += v.x * 1664525u;
    v ^= v >> 16u;
    return float(v.x & 0x00FFFFFFu) / 16777216.0;
}

// The tonemapped picture (sRGB-encoded, as stored) as a monochrome camera feed, by push.effect.x.
[shader("fragment")]
float4 feedPs(FullscreenOut i) : SV_Target0
{
    const float strength = push.effect.x;
    const float noise = push.effect.y;
    const float time = push.effect.z;
    const uint frame = uint(push.effect.w);
    const float2 size = push.texel.zw;
    const int2 pixel = int2(i.position.xy);
    const float2 uv = i.position.xy * push.texel.xy;
    // Lines two pixels high at 1080p, so the grain and the tear read as the feed's, not the screen's.
    const float lineHeight = max(1.0, round(size.y / 540.0));
    const uint line = uint(i.position.y / lineHeight);

    // A slight barrel: the picture bulges as a tube's does, its corners kept where they are.
    const float2 d = uv - 0.5;
    const float k = 0.08 * strength;
    float2 at = 0.5 + d * (1.0 + k * dot(d, d) * 2.0) / (1.0 + k);
    // The tear: a narrow band rolls down the screen; within it, groups of lines shift sideways at
    // random, the most at its middle. Elsewhere lines only jitter a little with the noise.
    float band = frac(uv.y * push.feed.x - time * push.feed.y);
    band = 4.0 * band * (1.0 - band);
    band = pow(band, 12.0);
    const uint group = line / 3u;
    const float jitter = hash(uint2(group, frame)) - 0.5;
    at.x += jitter * (push.feed.z * 0.04 * band + 0.003 * noise);
    const float3 source = sampleSource(push.source, saturate(at));

    // Monochrome, the shadows lifted a little as a camera tube's response does, lifted to the floor.
    float y = dot(source, float3(0.299, 0.587, 0.114));
    y = pow(saturate(y), 0.85);
    y = lerp(push.feed.w, 1.0, y);
    // Grain, fresh each frame, in cells of the line height.
    const uint2 cell = uint2(i.position.xy / lineHeight);
    y += (hash(cell + uint2(frame * 7919u, frame * 104729u)) - 0.5) * (0.06 + 0.2 * noise);
    // Dropout: now and then a line goes to static.
    const float dropoutChance = 0.001 + 0.012 * noise;
    if (hash(uint2(line * 31u + 7u, frame)) < dropoutChance)
        y = lerp(y, hash(uint2(pixel.x / 3, frame + line)), 0.7);
    // Scanlines, the tube's vignette.
    y *= 1.0 - 0.12 * (0.5 + 0.5 * cos(i.position.y / lineHeight * 3.14159265));
    y *= 1.0 - 0.45 * smoothstep(0.55, 1.05, length(d) * 1.41421356);
    const float3 feed = saturate(y) * push.tint.rgb;
    const float3 picture = g_textures2D[push.source].Load(int3(pixel, 0)).rgb;
    return float4(lerp(picture, feed, saturate(strength)), 1.0);
}
