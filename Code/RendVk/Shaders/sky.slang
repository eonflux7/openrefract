// rend-rewrite M2.10: the sky dome (Sky/Sky.cpp). One shader for retail's dome techniques
// (SkyDome.fx), chosen by the record's mode:
// - no clouds (SkyDomeNV3xNoClouds): the sky texture; the position is placed with w = 10, as
//   vsSkyDomeNoClouds does;
// - clouds (SkyDomeNV3x): the sky lerped to the cloud layer by its alpha, the layer scrolled by
//   its offset and faded out from the fade start over the fade span (by the vertex's distance from
//   the dome's centre in object space), and not drawn below the dome's equator;
// - dual clouds (SkyDomeNV3xDualClouds): the two layers weighted by their lerp factors, faded, and
//   the sky lerped to them by their alpha;
// - under water (SkyDomeUnderWater): the fog colour.
// The lit techniques (SkyDomeNV3xLit, SkyDomeNV3xNoCloudsLit) add the lighting colour times the
// sky's alpha times the blend; the blend is 0 for the others. Colours are converted from the
// content's gamma space to the scene's linear space and scaled by the record's output factor: in the
// scene, the environment's intensity times the exposure (M3.4); in the environment's capture, 1.
//
// Since M6.8 the dome takes the fog in a band above the horizon (fog.slang, fogSky), but under water.
//
// The dome is put on the far plane (depth 0 in reverse-Z) and its depth is not written: it fills
// the pixels nothing else drew (Sky/Sky.h).
import bindless;
import frame;
import fog;

struct Push
{
    uint tableBuffer;
    uint recordOffset;
    uint frameBuffer;  // the scene's frame constants (M6.4: the motion); unset for a capture
    uint frameOffset;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct Attribute
{
    uint address;
    uint stride;
    uint type;
    uint pad;
};

// Sky.cpp, SkyRecord.
struct Record
{
    float4 toClip[4];   // columns
    float4 texOffset;   // the first layer's xy, the second's zw
    float4 clouds;      // fade start, fade span, the layers' weights
    float4 lighting;    // the lit colour, the blend
    float4 fogColour;
    float4 scale;       // position x, y, z; texture coordinates
    uint4 header;       // vertex buffer, mode, w of the positions (float bits)
    Attribute position;
    Attribute texcoord0;
    Attribute texcoord1;
    uint4 textures;     // sky, cloud, cloud 2
    uint4 samplers;     // clamp, wrap
    float4 output;      // x: the factor on the output colour
    float4 previousToClip[4];  // the last frame's toClip, unjittered (M6.4)
    float4 toWorld[4];  // columns of the dome-to-world matrix, around the viewer (M6.8)
    FogFrame fog;       // zeros for none
};

static const uint kModeNoClouds = 0;
static const uint kModeClouds = 1;
static const uint kModeDualClouds = 2;
static const uint kModeUnderWater = 3;

Record loadRecord()
{
    return g_buffers[push.tableBuffer].Load<Record>(push.recordOffset);
}

float4 loadAttribute(uint buffer, Attribute a, uint vertex)
{
    return loadElement(buffer, a.address + vertex * a.stride, a.type);
}

float3 toLinear(float3 c)
{
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

struct SkyOut
{
    float4 position : SV_Position;
    float2 uv : UV;
    float2 cloudUv : CLOUDUV;
    float2 cloudUv2 : CLOUDUV2;
    float fade : FADE;
    float3 direction : DIRECTION;  // from the viewer, world space, not unit length (M6.8)
    float4 previousClip : PREVIOUS;  // the motion's (M6.4)
};

[shader("vertex")]
SkyOut vsSky(uint vertex : SV_VulkanVertexID)
{
    const Record r = loadRecord();
    const uint buffer = r.header.x;
    const float3 position = loadAttribute(buffer, r.position, vertex).xyz * r.scale.xyz;
    const float2 uv = loadAttribute(buffer, r.texcoord0, vertex).xy * r.scale.w;
    const float2 uv1 = loadAttribute(buffer, r.texcoord1, vertex).xy * r.scale.w;

    const float4 p = float4(position, asfloat(r.header.z));
    SkyOut o;
    o.position = float4(dot(p, r.toClip[0]), dot(p, r.toClip[1]), 0.0, dot(p, r.toClip[3]));
    o.previousClip = float4(dot(p, r.previousToClip[0]), dot(p, r.previousToClip[1]), 0.0, dot(p, r.previousToClip[3]));
    const float4 q = float4(position, 1.0);
    o.direction = float3(dot(q, r.toWorld[0]), dot(q, r.toWorld[1]), dot(q, r.toWorld[2]));
    o.uv = uv;
    o.cloudUv = uv1 + r.texOffset.xy;
    o.cloudUv2 = uv1 + r.texOffset.zw;
    o.fade = (1.0 - saturate((length(position) - r.clouds.x) / r.clouds.y)) * (position.y > 0.0 ? 1.0 : 0.0);
    return o;
}

// The dome's colour.
float4 skyColour(SkyOut i)
{
    const Record r = loadRecord();
    const uint mode = r.header.y;
    if (mode == kModeUnderWater)
        return float4(toLinear(saturate(r.fogColour.rgb)) * r.output.x, 1.0);

    float4 sky = g_textures2D[r.textures.x].Sample(g_samplers[r.samplers.x], i.uv);
    sky.rgb += r.lighting.rgb * (sky.a * r.lighting.w);
    float3 colour = sky.rgb;
    if (mode == kModeClouds)
    {
        const float4 cloud = g_textures2D[r.textures.y].Sample(g_samplers[r.samplers.y], i.cloudUv) * i.fade;
        colour = lerp(sky.rgb, cloud.rgb, cloud.a);
    }
    else if (mode == kModeDualClouds)
    {
        const float4 cloud = g_textures2D[r.textures.y].Sample(g_samplers[r.samplers.y], i.cloudUv);
        const float4 cloud2 = g_textures2D[r.textures.z].Sample(g_samplers[r.samplers.y], i.cloudUv2);
        const float4 layers = (cloud * r.clouds.z + cloud2 * r.clouds.w) * i.fade;
        colour = lerp(sky.rgb, layers.rgb, layers.a);
    }
    const float3 fogged = fogSky(r.fog, normalize(i.direction), toLinear(saturate(colour)));
    return float4(fogged * r.output.x, 1.0);
}

// The environment's capture: the colour alone.
[shader("fragment")]
float4 psSky(SkyOut i) : SV_Target0
{
    return skyColour(i);
}

// The scene (M6.4): the colour and the dome's motion (frame.slang, sceneMotion: the last frame's
// image less this one's, the jitter left out). The dome's record carries the jitter in toClip; the
// motion takes it out through the frame constants' copy.
struct SkySceneOut
{
    float4 colour : SV_Target0;
    float2 motion : SV_Target1;
};

[shader("fragment")]
SkySceneOut psSkyScene(SkyOut i)
{
    SkySceneOut o;
    o.colour = skyColour(i);
    o.motion = sceneMotion(loadFrame(push.frameBuffer, push.frameOffset), i.position, i.previousClip);
    return o;
}
