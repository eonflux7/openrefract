// rend-rewrite M6.9: drawing the glare sprites (Glare/Glare.h, draw), one instanced draw into the scene
// pass after the blended draws.
//
// Instance i is the frame list's sprite i; six vertices make its square, facing the camera: around
// its world point, or around its direction at infinity (placed on the far plane). The vertex stage
// fades it by its visibility (glarevis.slang), by its angle from the view's axis when it has that
// fade, and hides it beyond the view's range or when nothing of it is left. The fragment stage reads
// the texture's linear colour (its alpha unused), times the sprite's luminance, pre-exposed, through
// the air as an additive draw (alpha 0, frame.slang): a world point takes the fog between it and the
// viewer, a sprite at infinity the sky's horizon band (fog.slang). It is added over the scene without
// a depth test, and its brightest channel goes into the scene's mask, as an additive particle's does
// (blended.slang). Native (README, Rules).
import bindless;
import frame;
import fog;

#include "Glare/Blocks.h"

// Glare.cpp, DrawPush.
struct DrawPush
{
    uint frameBuffer;  // the scene's frame constants (frame.slang)
    uint frameOffset;
    uint records;      // GlareRecord per slot
    uint list;         // the slots that draw this frame
    uint visibility;   // a float per slot
    uint pad0;
    uint pad1;
    uint pad2;
};
[[vk::push_constant]] ConstantBuffer<DrawPush> push;

struct VsOut
{
    float4 position : SV_Position;
    float2 uv;
    nointerpolation float3 centre;     // the world point, or the direction at infinity
    nointerpolation float4 luminance;  // rgb: per unit of the texture, fades applied; w: 1 at infinity
    nointerpolation uint texture;
    nointerpolation uint sampler;
};

// The corner of the square `corner` (0..5, two triangles) as x and y in -1..1.
float2 cornerOf(uint corner)
{
    const float2 corners[6] = {float2(-1.0, -1.0), float2(1.0, -1.0), float2(-1.0, 1.0),
                               float2(-1.0, 1.0), float2(1.0, -1.0), float2(1.0, 1.0)};
    return corners[min(corner, 5u)];
}

[shader("vertex")]
VsOut vsMain(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const uint slot = g_buffers[push.list].Load(instance * 4);
    const GlareRecord r = g_buffers[push.records].Load<GlareRecord>(slot * kGlareRecordBytes);
    const float visibility = asfloat(g_buffers[push.visibility].Load(slot * 4));
    const bool infinite = r.place.w == 0.0;
    const float3 camera = f.cameraPosition.xyz;
    const float3 right = f.worldToView[0].xyz;
    const float3 up = f.worldToView[1].xyz;
    const float3 forward = f.worldToView[2].xyz;

    float fade = visibility;
    const float3 toSprite = infinite ? r.place.xyz : r.place.xyz - camera;
    const float distance = length(toSprite);
    if (r.size.z != 0.0 && distance > 0.0)
        fade *= saturate((dot(toSprite / distance, forward) + r.size.w) * r.size.z);
    if (!infinite && f.depth.z > 0.0 && distance > f.depth.z)
        fade = 0.0;

    VsOut o;
    const float2 c = cornerOf(vertex);
    const float3 offset = (right * c.x + up * c.y) * r.size.x;
    float4 clip;
    if (infinite)
    {
        const float4 h = float4(r.place.xyz + offset, 0.0);
        clip = float4(dot(h, f.viewProjection[0]), dot(h, f.viewProjection[1]), 0.0, dot(h, f.viewProjection[3]));
    }
    else
        clip = worldToClip(f, r.place.xyz + offset);
    const float3 luminance = r.colour.rgb * fade;
    // Nothing left to add: the square collapses and draws nothing.
    if (max(luminance.r, max(luminance.g, luminance.b)) <= 0.0 || r.refs.x == 0)
        clip = float4(0.0, 0.0, 0.0, 0.0);
    o.position = clip;
    o.uv = float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
    o.centre = r.place.xyz;
    o.luminance = float4(luminance, infinite ? 1.0 : 0.0);
    o.texture = r.refs.x;
    o.sampler = r.refs.y;
    return o;
}

// The colour over the scene and the mask (Scene.h); the locations are explicit, as blended.slang's.
struct GlareOut
{
    [[vk::location(0)]] float4 colour : SV_Target0;
    [[vk::location(2)]] float4 mask : SV_Target2;
};

[shader("fragment")]
GlareOut psMain(VsOut i)
{
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const float3 texel = g_textures2D[NonUniformResourceIndex(i.texture)]
                             .Sample(g_samplers[NonUniformResourceIndex(i.sampler)], i.uv).rgb;
    float4 premultiplied = float4(texel * i.luminance.rgb * f.light.exposure.x, 0.0);
    if (i.luminance.w != 0.0)
        premultiplied.rgb *= fogSkyTransmittance(f.fog, i.centre);
    else
        premultiplied = air(f, i.centre, premultiplied);
    GlareOut o;
    o.colour = premultiplied;
    o.mask = float4(saturate(max(premultiplied.r, max(premultiplied.g, premultiplied.b))), 0.0, 0.0, 0.0);
    return o;
}
