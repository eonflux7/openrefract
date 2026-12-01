// rend-rewrite M6.4: the temporal resolve (Scene/AntiAliasing.h). One pixel of the history: this
// frame's scene, filtered back onto the unjittered pixel grid, blended into the last frame's history
// reprojected by the scene's motion. The history is clipped to the colours of the pixel's
// neighbourhood this frame (a variance box in YCoCg), so what the last frame showed and this one no
// longer does (a disocclusion, a change of light) does not linger. The blend takes more of this
// frame where the scene's mask says a blended draw or water covers the pixel, since they have no
// motion of their own, and where the history is read between its pixels, since each such read
// softens it a little. The resolve works on colours compressed by c / (1 + luma) (Karis 2014), so a
// lone bright sample does not dominate its neighbourhood, and writes linear HDR. Native (README,
// Rules).
import bindless;

// AntiAliasing.cpp, TemporalPush.
struct Push
{
    uint colour;
    uint motion;
    uint mask;
    uint history;   // the last frame's
    uint sampler;   // linear, clamped
    uint flags;     // kHistoryValid
    float2 jitter;  // pixels: the scene's image is this far from the unjittered one
    float4 target;  // width, height, 1 / width, 1 / height
};
static const uint kHistoryValid = 1;

[[vk::push_constant]] ConstantBuffer<Push> push;

// How much of this frame a pixel takes: where the history is read at its pixels' centres, where it
// is read halfway between them, and where the mask is full.
static const float kBlend = 0.1;
static const float kBetweenBlend = 0.2;
static const float kMaskedBlend = 0.7;
// The falloff of the Gaussian that filters this frame onto the pixel's centre, exp(-kFilter d^2) at
// d pixels: 3.0 rather than the usual fit of Blackman-Harris (2.29) keeps more of the textures'
// detail, with the edges still resolved (M6.4 notes).
static const float kFilter = 3.0;
// The width of the variance box in standard deviations.
static const float kBoxWidth = 1.0;

struct FullscreenOut
{
    float4 position : SV_Position;
};

[shader("vertex")]
FullscreenOut fullscreenVs(uint id : SV_VertexID)
{
    const float2 uv = float2((id << 1) & 2, id & 2);
    FullscreenOut o;
    o.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

float luma(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float3 rgbToYCoCg(float3 c)
{
    return float3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

float3 yCoCgToRgb(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// Into the space the resolve works in, and back.
float3 toWork(float3 c)
{
    c = max(c, 0.0);
    return rgbToYCoCg(c / (1.0 + luma(c)));
}

float3 fromWork(float3 w)
{
    const float3 c = max(yCoCgToRgb(w), 0.0);
    return c / max(1.0 - luma(c), 1e-4);
}

float3 sampleHistory(float2 uv)
{
    return g_textures2D[push.history].SampleLevel(g_samplers[push.sampler], uv, 0).rgb;
}

// The history at `uv`, filtered with a Catmull-Rom spline in five bilinear taps (the four corner
// taps' weights are small enough to leave out), not below 0.
float3 catmullRom(float2 uv)
{
    const float2 position = uv * push.target.xy;
    const float2 centre = floor(position - 0.5) + 0.5;
    const float2 f = position - centre;
    const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const float2 w3 = f * f * (-0.5 + 0.5 * f);
    const float2 w12 = w1 + w2;
    const float2 p0 = (centre - 1.0) * push.target.zw;
    const float2 p3 = (centre + 2.0) * push.target.zw;
    const float2 p12 = (centre + w2 / w12) * push.target.zw;
    float3 sum = sampleHistory(float2(p12.x, p0.y)) * (w12.x * w0.y);
    sum += sampleHistory(float2(p0.x, p12.y)) * (w0.x * w12.y);
    sum += sampleHistory(p12) * (w12.x * w12.y);
    sum += sampleHistory(float2(p3.x, p12.y)) * (w3.x * w12.y);
    sum += sampleHistory(float2(p12.x, p3.y)) * (w12.x * w3.y);
    const float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(sum / weight, 0.0);
}

// `h` moved towards the box's centre until it is inside the box (Playdead 2016).
float3 clipToBox(float3 h, float3 lo, float3 hi)
{
    const float3 centre = 0.5 * (hi + lo);
    const float3 extent = 0.5 * (hi - lo) + 1e-5;
    const float3 v = h - centre;
    const float3 a = abs(v / extent);
    const float m = max(a.x, max(a.y, a.z));
    return m > 1.0 ? centre + v / m : h;
}

[shader("fragment")]
float4 resolvePs(FullscreenOut i) : SV_Target0
{
    const int2 p = int2(i.position.xy);
    const int2 last = int2(push.target.xy) - 1;
    // The neighbourhood: its colours' moments and bounds, this frame filtered onto the pixel's centre
    // (a Gaussian over the samples' unjittered places, kFilter), and the motion of the
    // longest in it, so an edge of a moving surface takes the surface's motion.
    float3 m1 = float3(0.0, 0.0, 0.0);
    float3 m2 = float3(0.0, 0.0, 0.0);
    float3 lo = float3(1e9, 1e9, 1e9);
    float3 hi = float3(-1e9, -1e9, -1e9);
    float3 filtered = float3(0.0, 0.0, 0.0);
    float weights = 0.0;
    float2 motion = float2(0.0, 0.0);
    float longest = -1.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            const int2 q = clamp(p + int2(x, y), int2(0, 0), last);
            const float3 c = toWork(g_textures2D[push.colour].Load(int3(q, 0)).rgb);
            m1 += c;
            m2 += c * c;
            lo = min(lo, c);
            hi = max(hi, c);
            const float2 d = float2(x, y) - push.jitter;
            const float w = exp(-kFilter * dot(d, d));
            filtered += c * w;
            weights += w;
            const float2 m = g_textures2D[push.motion].Load(int3(q, 0)).xy;
            const float l = dot(m, m);
            if (l > longest)
            {
                longest = l;
                motion = m;
            }
        }
    filtered /= weights;
    if ((push.flags & kHistoryValid) == 0)
        return float4(fromWork(filtered), 1.0);
    const float2 uv = (float2(p) + 0.5) * push.target.zw;
    const float2 before = uv - motion;
    if (any(before < 0.0) || any(before > 1.0))
        return float4(fromWork(filtered), 1.0);

    const float3 mean = m1 / 9.0;
    const float3 sigma = sqrt(abs(m2 / 9.0 - mean * mean));
    const float3 history = clipToBox(toWork(catmullRom(before)), max(lo, mean - kBoxWidth * sigma),
                                     min(hi, mean + kBoxWidth * sigma));
    // How far between the history's pixel centres it was read: 0 at a centre, 1 halfway, on the
    // axis furthest from one.
    const float2 offset = frac(before * push.target.xy - 0.5);
    const float2 between = 4.0 * offset * (1.0 - offset);
    const float mask = g_textures2D[push.mask].Load(int3(p, 0)).r;
    const float blend = lerp(lerp(kBlend, kBetweenBlend, max(between.x, between.y)), kMaskedBlend, saturate(mask));
    return float4(fromWork(lerp(history, filtered, blend)), 1.0);
}
