// rend-rewrite M6.4: SMAA (Scene/AntiAliasing.h), the reference implementation (External/smaa,
// unmodified) with the bindless table's textures and samplers as its porting functions and the high
// preset: luma edge detection on the tonemapped image as stored (gamma-encoded), the blend weights
// from the precomputed area and search textures, and the neighbourhood blending in linear (the image
// read through its sRGB view), encoded back for the UNORM swapchain. Native (README, Rules).
import bindless;

// AntiAliasing.cpp, SmaaPush.
struct Push
{
    uint colour;      // the tonemapped image, gamma-encoded
    uint colourSrgb;  // the same through its sRGB view
    uint edges;
    uint weights;
    uint area;
    uint search;
    uint linearSampler;
    uint pointSampler;
    float4 metrics;   // 1 / width, 1 / height, width, height
};

[[vk::push_constant]] ConstantBuffer<Push> push;

#define SMAA_RT_METRICS push.metrics
#define SMAA_CUSTOM_SL 1
#define SMAA_PRESET_HIGH 1
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(g_samplers[push.linearSampler], coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(g_samplers[push.pointSampler], coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(g_samplers[push.linearSampler], coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(g_samplers[push.linearSampler], coord)
#define SMAASamplePoint(tex, coord) tex.Sample(g_samplers[push.pointSampler], coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(g_samplers[push.linearSampler], coord, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
#include "External/smaa/SMAA.hlsl"

// One triangle that covers the target, with its texture coordinates.
void fullscreen(uint id, out float4 position, out float2 uv)
{
    uv = float2((id << 1) & 2, id & 2);
    position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
}

struct EdgeOut
{
    float4 position : SV_Position;
    float2 uv : UV;
    float4 offset0 : OFFSET0;
    float4 offset1 : OFFSET1;
    float4 offset2 : OFFSET2;
};

[shader("vertex")]
EdgeOut edgeVs(uint id : SV_VertexID)
{
    EdgeOut o;
    fullscreen(id, o.position, o.uv);
    float4 offset[3];
    SMAAEdgeDetectionVS(o.uv, offset);
    o.offset0 = offset[0];
    o.offset1 = offset[1];
    o.offset2 = offset[2];
    return o;
}

[shader("fragment")]
float2 edgePs(EdgeOut i) : SV_Target0
{
    float4 offset[3] = { i.offset0, i.offset1, i.offset2 };
    return SMAALumaEdgeDetectionPS(i.uv, offset, g_textures2D[push.colour]);
}

struct WeightOut
{
    float4 position : SV_Position;
    float2 uv : UV;
    float2 pixel : PIXEL;
    float4 offset0 : OFFSET0;
    float4 offset1 : OFFSET1;
    float4 offset2 : OFFSET2;
};

[shader("vertex")]
WeightOut weightVs(uint id : SV_VertexID)
{
    WeightOut o;
    fullscreen(id, o.position, o.uv);
    float4 offset[3];
    SMAABlendingWeightCalculationVS(o.uv, o.pixel, offset);
    o.offset0 = offset[0];
    o.offset1 = offset[1];
    o.offset2 = offset[2];
    return o;
}

[shader("fragment")]
float4 weightPs(WeightOut i) : SV_Target0
{
    float4 offset[3] = { i.offset0, i.offset1, i.offset2 };
    return SMAABlendingWeightCalculationPS(i.uv, i.pixel, offset, g_textures2D[push.edges], g_textures2D[push.area],
                                           g_textures2D[push.search], float4(0.0, 0.0, 0.0, 0.0));
}

struct BlendOut
{
    float4 position : SV_Position;
    float2 uv : UV;
    float4 offset : OFFSET;
};

[shader("vertex")]
BlendOut blendVs(uint id : SV_VertexID)
{
    BlendOut o;
    fullscreen(id, o.position, o.uv);
    SMAANeighborhoodBlendingVS(o.uv, o.offset);
    return o;
}

float3 linearToSrgb(float3 c)
{
    const float3 low = c * 12.92;
    const float3 high = 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055;
    return select(c <= 0.0031308, low, high);
}

[shader("fragment")]
float4 blendPs(BlendOut i) : SV_Target0
{
    const float4 c = SMAANeighborhoodBlendingPS(i.uv, i.offset, g_textures2D[push.colourSrgb], g_textures2D[push.weights]);
    return float4(linearToSrgb(saturate(c.rgb)), 1.0);
}
