// rend-rewrite M5.11: the water's wave simulation (Water/Water.cpp). Each frame that draws water:
//
// - csRows, a workgroup per row of every cascade's grid: the spectrum at the water's time from the
//   initial one the CPU made (h(k, t) = h0(k) e^{i w t} + conj(h0(-k)) e^{-i w t}, w quantised to
//   whole turns over the loop period so the waves repeat seamlessly), turned into three complex
//   fields that each pack two real ones: the slopes (x and z), the horizontal displacement's
//   derivatives along its own axis (xx and zz) and its cross derivative (xz); then an inverse FFT
//   along x, into the scratch buffer.
// - csColumns, a workgroup per column of one cascade: the inverse FFT along z, then the cascade's
//   texture: the slopes, their mean square and the foam where the displaced surface would fold (its
//   Jacobian below a threshold).
// - csMips, one workgroup per cascade: the texture's mips, each the mean of four texels of the one
//   below, so a mip holds the mean slope and the mean square slope over its area.
//
// The grids are 128 x 128, wave numbers k = 2 pi (i - 64, j - 64) / size; the inverse transform is
// sum F(k) e^{i k x} without normalisation, so h0 holds each mode's amplitude. Native (README, Rules).
import bindless;

// The bindless table's buffer binding (bindless.slang), declared writable for the scratch buffer.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];
// The storage binding declared with the cascades' format, so a mip can read the one below it.
[[vk::binding(6, 0)]] [format("rgba16f")] RWTexture2D<float4> g_storageWaves[];

// Water.cpp, SimPush.
struct SimPush
{
    uint spectrum;  // h0: a float2 per mode, cascade by cascade, row (z) by row
    uint scratch;   // three float2 fields per cascade, each row by row
    uint cascade;   // csColumns and csMips: the cascade
    uint target;    // csColumns: the cascade's texture's mip 0 (storage)
    float4 size;    // xyz: each cascade's size (m); w: the time (s), within the loop period
    float4 params;  // x: the choppiness, y: the Jacobian where foam starts, z: over how much it grows to
                    // full, w: the loop period (s)
    uint4 mipsLow;  // csMips: the storage indices of mips 0 to 3
    uint4 mipsHigh; // and 4 to 7
};
[[vk::push_constant]] ConstantBuffer<SimPush> push;

static const uint kN = 128;
static const uint kHalf = 64;
static const uint kFields = 3;
static const float kTwoPi = 6.28318530718;
static const float kGravity = 9.81;

groupshared float2 s_line[2][kFields][kN];

float2 cmul(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

float2 conj(float2 a)
{
    return float2(a.x, -a.y);
}

// i times a.
float2 timesI(float2 a)
{
    return float2(-a.y, a.x);
}

// The inverse FFT of the three fields in s_line[0], 64 threads each doing one radix-2 butterfly per
// stage (Stockham's autosort form, Govindaraju et al. 2008). Returns the half of s_line holding the
// result.
uint inverseFft(uint t)
{
    uint src = 0;
    for (uint ns = 1; ns < kN; ns *= 2)
    {
        GroupMemoryBarrierWithGroupSync();
        const uint k = t & (ns - 1);
        const float angle = kTwoPi * float(k) / float(ns * 2);
        const float2 w = float2(cos(angle), sin(angle));
        const uint out = (t / ns) * ns * 2 + k;
        for (uint f = 0; f < kFields; ++f)
        {
            const float2 v0 = s_line[src][f][t];
            const float2 v1 = cmul(s_line[src][f][t + kHalf], w);
            s_line[1 - src][f][out] = v0 + v1;
            s_line[1 - src][f][out + ns] = v0 - v1;
        }
        src = 1 - src;
    }
    GroupMemoryBarrierWithGroupSync();
    return src;
}

float2 loadSpectrum(uint cascade, uint i, uint j)
{
    return asfloat(g_buffers[push.spectrum].Load2(((cascade * kN + j) * kN + i) * 8));
}

uint scratchAddress(uint cascade, uint field, uint i, uint j)
{
    return (((cascade * kFields + field) * kN + j) * kN + i) * 8;
}

// The three fields of mode (i, j) of `cascade` at the push's time, into s_line[0] at `i`.
void spectrumAt(uint cascade, uint i, uint j)
{
    const float size = cascade == 0 ? push.size.x : cascade == 1 ? push.size.y : push.size.z;
    const float2 k = kTwoPi / size * float2(float(i) - float(kHalf), float(j) - float(kHalf));
    const float kl = length(k);
    float2 a = float2(0.0, 0.0), b = float2(0.0, 0.0), c = float2(0.0, 0.0);
    if (kl > 0.0)
    {
        // The frequency in whole turns over the loop period, the phase from the turns made so far.
        const float period = push.params.w;
        const float turns = floor(sqrt(kGravity * kl) * period / kTwoPi);
        const float phase = kTwoPi * frac(turns * (push.size.w / period));
        const float2 e = float2(cos(phase), sin(phase));
        const float2 h0 = loadSpectrum(cascade, i, j);
        const float2 h0m = loadSpectrum(cascade, (kN - i) % kN, (kN - j) % kN);
        const float2 h = cmul(h0, e) + cmul(conj(h0m), conj(e));
        // Slopes: i kx h and i kz h, packed as one plus i times the other.
        a = timesI(h * k.x) - h * k.y;
        // The displacement -i k/|k| h: its derivatives kx^2/|k| h, kz^2/|k| h and kx kz/|k| h.
        b = h * (k.x * k.x / kl) + timesI(h * (k.y * k.y / kl));
        c = h * (k.x * k.y / kl);
    }
    s_line[0][0][i] = a;
    s_line[0][1][i] = b;
    s_line[0][2][i] = c;
}

// Group (j, cascade): row j of the cascade's grid, along x.
[shader("compute")]
[numthreads(64, 1, 1)]
void csRows(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
    const uint j = group.x;
    const uint cascade = group.y;
    const uint t = thread.x;
    spectrumAt(cascade, t, j);
    spectrumAt(cascade, t + kHalf, j);
    const uint r = inverseFft(t);
    for (uint f = 0; f < kFields; ++f)
    {
        g_rw[push.scratch].Store2(scratchAddress(cascade, f, t, j), asuint(s_line[r][f][t]));
        g_rw[push.scratch].Store2(scratchAddress(cascade, f, t + kHalf, j), asuint(s_line[r][f][t + kHalf]));
    }
}

// The texel at (i, j) from the transformed fields at z index j of s_line[r].
float4 texel(uint r, uint i, uint j)
{
    // The grid's wave numbers start at -64: every result alternates in sign over x and z.
    const float sign = ((i + j) & 1) != 0 ? -1.0 : 1.0;
    const float2 slope = s_line[r][0][j] * sign;
    const float2 stretch = s_line[r][1][j] * (sign * push.params.x);
    const float shear = s_line[r][2][j].x * (sign * push.params.x);
    const float jacobian = (1.0 + stretch.x) * (1.0 + stretch.y) - shear * shear;
    const float foam = saturate((push.params.y - jacobian) / max(push.params.z, 1e-4));
    return float4(slope, dot(slope, slope), foam);
}

// Group i: column i of the push's cascade, along z, then its texels.
[shader("compute")]
[numthreads(64, 1, 1)]
void csColumns(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
    const uint i = group.x;
    const uint cascade = push.cascade;
    const uint t = thread.x;
    for (uint f = 0; f < kFields; ++f)
    {
        s_line[0][f][t] = asfloat(g_buffers[push.scratch].Load2(scratchAddress(cascade, f, i, t)));
        s_line[0][f][t + kHalf] = asfloat(g_buffers[push.scratch].Load2(scratchAddress(cascade, f, i, t + kHalf)));
    }
    const uint r = inverseFft(t);
    g_storage[push.target].Store(uint2(i, t), texel(r, i, t));
    g_storage[push.target].Store(uint2(i, t + kHalf), texel(r, i, t + kHalf));
}

uint mipIndex(uint level)
{
    return level < 4 ? push.mipsLow[level] : push.mipsHigh[level - 4];
}

// One workgroup: every mip of the push's cascade's texture from mip 0, one level after another.
[shader("compute")]
[numthreads(256, 1, 1)]
void csMips(uint3 thread : SV_GroupThreadID)
{
    const uint t = thread.x;
    for (uint level = 1; level < 8; ++level)
    {
        const uint size = kN >> level;
        const uint source = mipIndex(level - 1);
        const uint target = mipIndex(level);
        for (uint n = t; n < size * size; n += 256)
        {
            const uint2 at = uint2(n % size, n / size);
            const uint2 below = at * 2;
            const float4 sum = g_storageWaves[source][below] + g_storageWaves[source][below + uint2(1, 0)] +
                               g_storageWaves[source][below + uint2(0, 1)] + g_storageWaves[source][below + uint2(1, 1)];
            g_storageWaves[target][at] = sum * 0.25;
        }
        DeviceMemoryBarrierWithGroupSync();
    }
}
