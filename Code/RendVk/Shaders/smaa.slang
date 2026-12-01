// rend-rewrite M6.4: SMAA and SMAA T2x (Scene/AntiAliasing.h), the reference implementation
// (External/smaa, unmodified) with the bindless table's textures and samplers as its porting
// functions and the ultra preset: luma edge detection on the tonemapped image as stored
// (gamma-encoded), its threshold predicated on the scene's depth; the blend weights from the
// precomputed area and search textures, for this frame's sub-pixel offset under T2x; the
// neighbourhood blending in linear (the image read through its sRGB view), encoded back for the
// UNORM targets; and under T2x the reference's temporal resolve of this frame's and the last one's
// results. Native (README, Rules).
import bindless;

// AntiAliasing.cpp, SmaaPush.
struct Push
{
    uint colour;         // the tonemapped image, gamma-encoded
    uint colourSrgb;     // the same through its sRGB view
    uint edges;
    uint weights;
    uint area;
    uint search;
    uint linearSampler;
    uint pointSampler;
    uint motion;         // the scene's (Scene.h): this frame's place less the last one's, in texture coordinates
    uint mask;           // the scene's: what has no motion of its own
    uint depth;          // the scene's, reverse-Z
    uint current;        // T2x: this frame's blended result, through its sRGB view
    uint previous;       // T2x: the last frame's, the same
    uint flags;          // kPreviousValid
    float2 depthRange;   // the view's near and far distances
    float4 metrics;      // 1 / width, 1 / height, width, height
    float4 subsample;    // the weights' subsampleIndices: 0 for SMAA, this frame's offset's under T2x
};
static const uint kPreviousValid = 1;

[[vk::push_constant]] ConstantBuffer<Push> push;

// The predication's input: the depth's distance on a log scale, scaled so that SMAA's predication
// threshold (0.01) is a step of about 5 % in distance, a jump between surfaces rather than the slope
// of one. Read through the reference's gather hook, which only its predication uses.
static const float kPredicationScale = 0.2;

float4 predicationGather(Texture2D tex, float2 coord)
{
    const float4 d = tex.GatherRed(g_samplers[push.pointSampler], coord);
    const float n = push.depthRange.x;
    const float f = push.depthRange.y;
    const float4 distance = n * f / (d * (f - n) + n);
    return kPredicationScale * log(max(distance, n));
}

#define SMAA_RT_METRICS push.metrics
#define SMAA_CUSTOM_SL 1
#define SMAA_PRESET_ULTRA 1
#define SMAA_PREDICATION 1
#define SMAA_REPROJECTION 1
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(g_samplers[push.linearSampler], coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(g_samplers[push.pointSampler], coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(g_samplers[push.linearSampler], coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(g_samplers[push.linearSampler], coord)
#define SMAASamplePoint(tex, coord) tex.Sample(g_samplers[push.pointSampler], coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(g_samplers[push.linearSampler], coord, offset)
#define SMAAGather(tex, coord) predicationGather(tex, coord)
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
    return SMAALumaEdgeDetectionPS(i.uv, offset, g_textures2D[push.colour], g_textures2D[push.depth]);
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
                                           g_textures2D[push.search], push.subsample);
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

// SMAA: into the swapchain, opaque.
[shader("fragment")]
float4 blendPs(BlendOut i) : SV_Target0
{
    const float4 c = SMAANeighborhoodBlendingPS(i.uv, i.offset, g_textures2D[push.colourSrgb], g_textures2D[push.weights],
                                                g_textures2D[push.motion]);
    return float4(linearToSrgb(saturate(c.rgb)), 1.0);
}

// SMAA T2x: into this frame's result, the motion's length packed into the alpha for the resolve.
[shader("fragment")]
float4 blendT2xPs(BlendOut i) : SV_Target0
{
    const float4 c = SMAANeighborhoodBlendingPS(i.uv, i.offset, g_textures2D[push.colourSrgb], g_textures2D[push.weights],
                                                g_textures2D[push.motion]);
    return float4(linearToSrgb(saturate(c.rgb)), c.a);
}

// SMAA T2x's resolve: this frame's result and the last one's reprojected, in linear, the last one
// weighed down where the two motions differ (the reference) and where the mask is set, since the
// blended draws and the water have no motion of their own (not the reference's). Only this frame's
// after a cut.
[shader("fragment")]
float4 resolvePs(BlendOut i) : SV_Target0
{
    const float4 current = SMAASamplePoint(g_textures2D[push.current], i.uv);
    if ((push.flags & kPreviousValid) == 0)
        return float4(linearToSrgb(saturate(current.rgb)), 1.0);
    const float4 resolved = SMAAResolvePS(i.uv, g_textures2D[push.current], g_textures2D[push.previous],
                                          g_textures2D[push.motion]);
    const float mask = saturate(SMAASamplePoint(g_textures2D[push.mask], i.uv).r);
    return float4(linearToSrgb(saturate(lerp(resolved.rgb, current.rgb, mask))), 1.0);
}
