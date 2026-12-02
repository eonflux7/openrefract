// rend-rewrite M6.9: the glare sprites' visibility pass (Glare/Glare.h, update).
//
// One workgroup per sprite in the frame's list, one thread per sample: kGlareSamples points on a disc
// of the sprite's test radius around its centre, facing the camera (a Vogel spiral, so the disc is
// covered evenly), each projected with the last frame's camera onto the last frame's depth. For a
// world point the disc lies at the centre pulled one radius towards the camera, and a sample is
// visible where the depth there lies beyond it; for a sprite at infinity, where nothing was drawn
// (the sky). Samples outside the view, or behind the camera, are left out. The share of visible
// samples among the rest, 0 when none is left, is where the sprite's visibility moves to, with its
// time constant. Without a last depth the visibilities are kept. Native (README, Rules).
import bindless;

#include "Glare/Blocks.h"

// The bindless table's buffer binding (bindless.slang), declared writable: the visibilities are
// written through it.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Glare.cpp, VisPush.
struct VisPush
{
    uint records;     // GlareRecord per slot
    uint list;        // the slots that draw this frame
    uint count;
    uint visibility;  // a float per slot, kept from frame to frame
    uint constants;   // VisConstants, from byte constantsOffset
    uint constantsOffset;
    uint depth;       // the last frame's depth; 0: none
    uint width;
    uint height;
    float dt;
    uint pad0;
    uint pad1;
};
[[vk::push_constant]] ConstantBuffer<VisPush> push;

// Glare.cpp, VisConstants: the last frame's camera.
struct VisConstants
{
    float4 viewProjection[4];  // columns, y down: clip j = dot(float4(world, 1), viewProjection[j])
    float4 camera;             // xyz; w: the projection's p10
    float4 right;              // the camera's axes in the world; right.w: the projection's p14
    float4 up;
};

static const float kGoldenAngle = 2.39996323;

groupshared uint s_seen;
groupshared uint s_visible;

[shader("compute")]
[numthreads(kGlareSamples, 1, 1)]
void csVisibility(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    const uint t = local.x;
    if (t == 0)
    {
        s_seen = 0;
        s_visible = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    const uint slot = g_buffers[push.list].Load(group.x * 4);
    const GlareRecord r = g_buffers[push.records].Load<GlareRecord>(slot * kGlareRecordBytes);
    if (push.depth != 0)
    {
        const VisConstants c = g_buffers[push.constants].Load<VisConstants>(push.constantsOffset);
        const bool infinite = r.place.w == 0.0;
        // The sample's place on the disc.
        const float radius = sqrt((float(t) + 0.5) / float(kGlareSamples));
        const float angle = float(t) * kGoldenAngle;
        const float2 onDisc = float2(cos(angle), sin(angle)) * radius * r.size.y;
        float4 h;
        if (infinite)
            h = float4(r.place.xyz + c.right.xyz * onDisc.x + c.up.xyz * onDisc.y, 0.0);
        else
        {
            const float3 toCamera = c.camera.xyz - r.place.xyz;
            const float distance = length(toCamera);
            const float3 centre = distance > r.size.y ? r.place.xyz + toCamera * (r.size.y / distance) : c.camera.xyz;
            h = float4(centre + c.right.xyz * onDisc.x + c.up.xyz * onDisc.y, 1.0);
        }
        const float4 clip = float4(dot(h, c.viewProjection[0]), dot(h, c.viewProjection[1]),
                                   dot(h, c.viewProjection[2]), dot(h, c.viewProjection[3]));
        if (clip.w > 1e-6)
        {
            const float2 ndc = clip.xy / clip.w;
            if (all(abs(ndc) < 1.0))
            {
                const int2 pixel = int2((ndc * 0.5 + 0.5) * float2(push.width, push.height));
                const int2 at = clamp(pixel, int2(0, 0), int2(int(push.width) - 1, int(push.height) - 1));
                const float d = g_textures2D[push.depth].Load(int3(at, 0)).r;
                // Reverse-Z, the sky left at 0: a surface's distance along the view from its depth, as the
                // projection's terms give it (depth = p10 + p14 / distance), against the sample's.
                const float p10 = c.camera.w, p14 = c.right.w;
                const bool visible = infinite ? d <= 0.0 : d <= p10 || p14 / (d - p10) >= clip.w;
                InterlockedAdd(s_seen, 1u);
                if (visible)
                    InterlockedAdd(s_visible, 1u);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (t != 0 || push.depth == 0)
        return;
    const float target = s_seen > 0 ? float(s_visible) / float(s_seen) : 0.0;
    const float previous = asfloat(g_rw[push.visibility].Load(slot * 4));
    const float step = r.colour.w > 0.0 ? 1.0 - exp(-push.dt / r.colour.w) : 1.0;
    const float v = saturate(previous + (target - previous) * step);
    g_rw[push.visibility].Store(slot * 4, asuint(v));
}
