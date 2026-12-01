// rend-rewrite M6.4: the sharpening after the temporal anti-aliasing settings (Scene/AntiAliasing.h),
// on the tonemapped image as stored (gamma-encoded). It is the robust contrast-adaptive sharpening
// (RCAS) of AMD FidelityFX Super Resolution 1.0, written again from its ffx_fsr1.h: each pixel is
// pushed away from its four neighbours by a negative lobe as large as the neighbourhood allows
// without leaving the range of its colours, so it sharpens without ringing, and less where the
// neighbourhood looks like noise. Native (README, Rules).
//
// RCAS: Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved. Permission is hereby
// granted, free of charge, to any person obtaining a copy of this software and associated
// documentation files (the "Software"), to deal in the Software without restriction, including
// without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is furnished to do so,
// subject to the following conditions: The above copyright notice and this permission notice shall
// be included in all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS
// IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
// OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
// ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR
// THE USE OR OTHER DEALINGS IN THE SOFTWARE.
import bindless;

// AntiAliasing.cpp, SharpenPush.
struct Push
{
    uint colour;
    float amount;  // 0 to 1: the lobe's share of the largest it may take
    int2 last;     // the image's last pixel
};

[[vk::push_constant]] ConstantBuffer<Push> push;

// The lobe's largest size: a quarter, less a sixteenth to keep it from ringing (FSR_RCAS_LIMIT).
static const float kLimit = 0.25 - 1.0 / 16.0;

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

float3 load(int2 p)
{
    return g_textures2D[push.colour].Load(int3(clamp(p, int2(0, 0), push.last), 0)).rgb;
}

// RCAS's luma, twice the usual weights' scale: blue and red half, green whole.
float rcasLuma(float3 c)
{
    return c.b * 0.5 + (c.r * 0.5 + c.g);
}

[shader("fragment")]
float4 sharpenPs(FullscreenOut i) : SV_Target0
{
    //    b
    //  d e f
    //    h
    const int2 p = int2(i.position.xy);
    const float3 b = load(p + int2(0, -1));
    const float3 d = load(p + int2(-1, 0));
    const float3 e = load(p);
    const float3 f = load(p + int2(1, 0));
    const float3 h = load(p + int2(0, 1));
    const float3 lo = min(min(b, d), min(f, h));
    const float3 hi = max(max(b, d), max(f, h));
    // The largest negative lobe that keeps e at or above 0, and at or below 1, in every channel.
    const float3 hitLo = min(lo, e) / max(4.0 * hi, 1e-5);
    const float3 hitHi = (1.0 - max(hi, e)) / min(4.0 * lo - 4.0, -1e-5);
    const float3 lobes = max(-hitLo, hitHi);
    float lobe = max(-kLimit, min(max(lobes.r, max(lobes.g, lobes.b)), 0.0)) * push.amount;
    // Less where e stands out from all four alike, the way noise does (FSR_RCAS_DENOISE).
    const float bL = rcasLuma(b), dL = rcasLuma(d), eL = rcasLuma(e), fL = rcasLuma(f), hL = rcasLuma(h);
    const float range = max(max(max(bL, dL), max(fL, hL)), eL) - min(min(min(bL, dL), min(fL, hL)), eL);
    const float noise = saturate(abs(0.25 * (bL + dL + fL + hL) - eL) / max(range, 1e-5));
    lobe *= 1.0 - 0.5 * noise;
    return float4((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), 1.0);
}
