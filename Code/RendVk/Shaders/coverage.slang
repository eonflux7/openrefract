// rend-rewrite M5.4: coverage-preserving mips (Texture/Coverage.h). A texture's mips lie in one
// buffer as stored (BC3 or BC2 blocks, or 8-bit RGBA or BGRA texels), followed by one 256-bin
// histogram of alpha per mip and one scale per mip. Three passes:
// - histogramCs, per mip: counts each texel's alpha (0..255, rounded) into the mip's histogram;
// - resolveCs, once: the top level's coverage at the cutoff, and for each mip the scale that brings
//   its coverage there;
// - rewriteCs, per mip from the second: multiplies each texel's alpha by its mip's scale, clamped
//   to 1, and stores it again (BC3 alpha blocks re-encoded), colour untouched.
// Native (README, Rules).
import bindless;

// The bindless table's buffer binding (bindless.slang), declared writable.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

static const uint kBc3 = 0;
static const uint kBc2 = 1;
static const uint kRgba8 = 2;  // alpha in the top byte of each texel's word (RGBA or BGRA)

// Coverage.cpp, Push.
struct Push
{
    uint buffer;     // bindless buffer index
    uint offset;     // this mip's first byte
    uint width;      // this mip's texels
    uint height;
    uint kind;       // kBc3, kBc2 or kRgba8
    uint histogram;  // the histograms' first byte: mip m's 256 words at histogram + m * 1024
    uint scales;     // the scales' first byte: mip m's float at scales + m * 4
    uint mip;
    uint mips;
    float cutoff;    // in 0..1
    uint pad0;
    uint pad1;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

// The eight alpha values a BC3 alpha block's endpoints give, 0..255.
float bc3Palette(uint a0, uint a1, uint index)
{
    if (index == 0)
        return float(a0);
    if (index == 1)
        return float(a1);
    if (a0 > a1)
        return (float(8 - index) * float(a0) + float(index - 1) * float(a1)) / 7.0;
    if (index == 6)
        return 0.0;
    if (index == 7)
        return 255.0;
    return (float(6 - index) * float(a0) + float(index - 1) * float(a1)) / 5.0;
}

// The 3-bit index of texel `t` (0..15) of a BC3 alpha block whose first two words are `w`.
uint bc3Index(uint2 w, uint t)
{
    const uint lo = (w.x >> 16) | (w.y << 16);  // index bits 0..31
    const uint hi = w.y >> 16;                  // index bits 32..47
    const uint p = 3 * t;
    if (p + 3 <= 32)
        return (lo >> p) & 7;
    if (p >= 32)
        return (hi >> (p - 32)) & 7;
    return ((lo >> p) | (hi << (32 - p))) & 7;
}

// Texel `t`'s alpha, 0..255, of the block or texel whose first word is at `at`.
void loadAlphas(uint at, out float alpha[16])
{
    const uint4 b = g_rw[push.buffer].Load4(at);
    for (uint t = 0; t < 16; ++t)
    {
        if (push.kind == kBc3)
            alpha[t] = bc3Palette(b.x & 0xFF, (b.x >> 8) & 0xFF, bc3Index(b.xy, t));
        else
        {
            const uint word = t < 8 ? b.x : b.y;
            alpha[t] = float((word >> (4 * (t & 7))) & 0xF) * 17.0;
        }
    }
}

// The units of a pass: blocks for BC formats, texels for 8-bit ones.
uint2 units()
{
    if (push.kind == kRgba8)
        return uint2(push.width, push.height);
    return uint2((push.width + 3) / 4, (push.height + 3) / 4);
}

uint bin(float alpha)
{
    return min(uint(alpha + 0.5), 255u);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void histogramCs(uint3 id : SV_DispatchThreadID)
{
    const uint2 n = units();
    if (id.x >= n.x * n.y)
        return;
    const uint2 unit = uint2(id.x % n.x, id.x / n.x);
    const uint histogram = push.histogram + push.mip * 1024;
    uint ignored;
    if (push.kind == kRgba8)
    {
        const uint word = g_rw[push.buffer].Load(push.offset + id.x * 4);
        g_rw[push.buffer].InterlockedAdd(histogram + bin(float(word >> 24)) * 4, 1, ignored);
        return;
    }
    float alpha[16];
    loadAlphas(push.offset + id.x * 16, alpha);
    for (uint t = 0; t < 16; ++t)
    {
        // Blocks of mips under 4 texels wide or high hold texels outside the mip.
        const uint2 texel = unit * 4 + uint2(t & 3, t >> 2);
        if (texel.x < push.width && texel.y < push.height)
            g_rw[push.buffer].InterlockedAdd(histogram + bin(alpha[t]) * 4, 1, ignored);
    }
}

// The number of mip `m`'s texels whose alpha is at least bin `from`.
uint countFrom(uint m, uint from)
{
    uint n = 0;
    for (uint b = from; b < 256; ++b)
        n += g_rw[push.buffer].Load(push.histogram + m * 1024 + b * 4);
    return n;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void resolveCs(uint3 id : SV_DispatchThreadID)
{
    const uint m = id.x;
    if (m >= push.mips)
        return;
    float scale = 1.0;
    const uint cutoffBin = min(uint(ceil(push.cutoff * 255.0 - 0.5)), 255u);
    const uint total0 = countFrom(0, 0);
    const uint total = countFrom(m, 0);
    const float coverage = total0 > 0 ? float(countFrom(0, cutoffBin)) / float(total0) : 0.0;
    if (m > 0 && coverage > 0.0 && total > 0)
    {
        // The highest bin at or above which the top level's share of this mip's texels lies, or
        // the one above it where that comes closer (texels of equal alpha move together).
        const float wanted = coverage * float(total);
        uint n = 0, above = 0;
        uint b = 255;
        for (;; --b)
        {
            above = n;
            n += g_rw[push.buffer].Load(push.histogram + m * 1024 + b * 4);
            if (float(n) >= wanted || b == 0)
                break;
        }
        if (b < 255 && wanted - float(above) < float(n) - wanted)
            ++b;
        scale = clamp(float(cutoffBin) / max(float(b), 1.0), 0.125, 16.0);
    }
    g_rw[push.buffer].Store(push.scales + m * 4, asuint(scale));
}

// A BC3 alpha block for `alpha` (0..255): its endpoints the largest and smallest values (eight-value
// mode, or one value), each texel the nearest of the palette.
uint2 encodeBc3Alpha(float alpha[16])
{
    float lo = 255.0, hi = 0.0;
    for (uint t = 0; t < 16; ++t)
    {
        lo = min(lo, alpha[t]);
        hi = max(hi, alpha[t]);
    }
    const uint a0 = uint(hi + 0.5);
    const uint a1 = uint(lo + 0.5);
    uint lowBits = 0, highBits = 0;
    if (a0 > a1)
    {
        for (uint t = 0; t < 16; ++t)
        {
            // Steps of the palette from a0 (0) to a1 (7); palette index 0 is a0, 1 is a1, 2..7
            // the steps between.
            const uint k = uint(clamp((float(a0) - alpha[t]) / float(a0 - a1) * 7.0 + 0.5, 0.0, 7.0));
            const uint index = k == 0 ? 0 : k == 7 ? 1 : k + 1;
            const uint p = 3 * t;
            if (p >= 32)
                highBits |= index << (p - 32);
            else
            {
                lowBits |= index << p;
                if (p + 3 > 32)
                    highBits |= index >> (32 - p);
            }
        }
    }
    return uint2(a0 | (a1 << 8) | (lowBits << 16), (lowBits >> 16) | (highBits << 16));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void rewriteCs(uint3 id : SV_DispatchThreadID)
{
    const uint2 n = units();
    if (id.x >= n.x * n.y)
        return;
    const float scale = asfloat(g_rw[push.buffer].Load(push.scales + push.mip * 4));
    if (push.kind == kRgba8)
    {
        const uint at = push.offset + id.x * 4;
        const uint word = g_rw[push.buffer].Load(at);
        const uint a = uint(min(float(word >> 24) * scale, 255.0) + 0.5);
        g_rw[push.buffer].Store(at, (word & 0xFFFFFF) | (a << 24));
        return;
    }
    const uint at = push.offset + id.x * 16;
    float alpha[16];
    loadAlphas(at, alpha);
    for (uint t = 0; t < 16; ++t)
        alpha[t] = min(alpha[t] * scale, 255.0);
    if (push.kind == kBc3)
    {
        g_rw[push.buffer].Store2(at, encodeBc3Alpha(alpha));
        return;
    }
    uint2 words = uint2(0, 0);
    for (uint t = 0; t < 16; ++t)
    {
        const uint v = uint(alpha[t] / 17.0 + 0.5);
        if (t < 8)
            words.x |= v << (4 * t);
        else
            words.y |= v << (4 * (t - 8));
    }
    g_rw[push.buffer].Store2(at, words);
}
