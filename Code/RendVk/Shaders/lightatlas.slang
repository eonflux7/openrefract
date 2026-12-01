// rend-rewrite M6.7: the light atlases' helpers (Lights/Lights.cpp): a cached face's slot copied into
// a live slot (copyVs, copyPs: the slot's depth written texel for texel, so the movers draw over the
// settled casters), and the debug inset (BF2_REND_VK_LIGHTS_DEBUG=atlas: the cached atlas, the live
// one in its lower right corner; brighter nearer the light, dark blue where nothing was drawn).
// Native (README, Rules).
import bindless;

// Lights.cpp, AtlasPush: scalars only, so the layout is C++'s.
struct Push
{
    uint source;
    uint pad0;
    float sourceX, sourceY;    // the slot copied, texels
    float targetX, targetY;    // where it goes, texels
    float side;
    float targetWidth, targetHeight;  // pixels
    float insetX, insetY, insetSide;  // pixels
    float sourceWidth, sourceHeight;
    uint live;
    float liveWidth, liveHeight;
    uint pad1, pad2, pad3;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

struct CopyOut
{
    float4 position : SV_Position;
};

static const float2 kCorners[6] = {float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0),
                                   float2(1.0, 0.0), float2(1.0, 1.0), float2(0.0, 1.0)};

[shader("vertex")]
CopyOut copyVs(uint vertex : SV_VertexID)
{
    const float2 pixel = float2(push.targetX, push.targetY) + kCorners[vertex] * push.side;
    CopyOut o;
    o.position = float4(pixel / float2(push.targetWidth, push.targetHeight) * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

[shader("fragment")]
void copyPs(CopyOut i, out float depth : SV_Depth)
{
    const int2 at = int2(floor(i.position.xy - float2(push.targetX, push.targetY) + float2(push.sourceX, push.sourceY)));
    depth = g_textures2D[push.source].Load(int3(at, 0)).r;
}

[shader("vertex")]
CopyOut insetVs(uint vertex : SV_VertexID)
{
    const float2 pixel = float2(push.insetX, push.insetY) + kCorners[vertex] * push.insetSide;
    CopyOut o;
    o.position = float4(pixel / float2(push.targetWidth, push.targetHeight) * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

[shader("fragment")]
float4 insetPs(CopyOut i) : SV_Target
{
    float2 uv = (i.position.xy - float2(push.insetX, push.insetY)) / push.insetSide;
    // The live atlas in the lower right quarter, at its own aspect.
    uint texture = push.source;
    float2 size = float2(push.sourceWidth, push.sourceHeight);
    if (push.live != 0 && uv.x > 0.75 && uv.y > 0.75)
    {
        texture = push.live;
        size = float2(push.liveWidth, push.liveHeight);
        uv = (uv - 0.75) * 4.0;
        uv.y *= size.x / max(size.y, 1.0);
        if (uv.y > 1.0)
            return float4(0.0, 0.0, 0.0, 1.0);
    }
    else
        uv.y *= size.x / max(size.y, 1.0);
    if (uv.y > 1.0)
        return float4(0.0, 0.0, 0.0, 1.0);
    const float d = g_textures2D[texture].Load(int3(int2(uv * size), 0)).r;
    if (d <= 0.0)
        return float4(0.02, 0.02, 0.12, 1.0);
    // Reverse-Z: 1 at the near plane; spread so a few metres read.
    const float v = saturate(pow(d, 0.15));
    return float4(v, v, v, 1.0);
}
