// rend-rewrite M1.4: the 2D draw helper's shader (Draw2D/Draw2D.h). One vertex format and one pair
// of entry points for the menu: positions in D3D9 clip space through a matrix, a colour from the
// vertex or a constant, optionally multiplied by a texture sampled at the vertex coordinates or at
// coordinates generated from the position, and the Swiff "selector" mix of texture and flat colour.
// Since M6.3 a second texture at the vertices' second coordinates can mask, blend into or replace the
// first (the HUD's masked quads, the name tags' bars and icons).
import bindless;

// Draw2D.cpp, Push. 128 bytes, the whole push constant range.
struct Push
{
    // Columns of the matrix the position is multiplied by (a row vector times the matrix): output
    // component j is dot(float4(x, y, z, 1), column[j]), z being 0 without kDepth. It includes the move to Vulkan's clip
    // space and D3D9's pixel centres.
    float4 column[4];
    float4 colour;   // the colour without kVertexColour
    float4 texGenS;  // with kTexGen: u = dot(float4(x, y, 0, 1), texGenS)
    // With kTexGen: v = dot(float4(x, y, 0, 1), texGenT). Otherwise the second layer: x is its
    // table index (asuint), y how it joins (asuint, the kLayer2* values), z the mix value.
    float4 texGenT;
    uint texture;    // table indices, with kTexture
    uint sampler;
    uint flags;      // the k* bits below
    uint alphaTest;  // 0: off; else compare op + 1 in bits 8-15, reference in bits 0-7
};

[[vk::push_constant]] ConstantBuffer<Push> push;

static const uint kVertexColour = 1;
static const uint kTexture = 2;
static const uint kTexGen = 4;
static const uint kSelector = 8;
static const uint kDepth = 16;

// Draw2D.h, Layer2.
static const uint kLayer2MaskAlpha = 1;
static const uint kLayer2Lerp = 2;
static const uint kLayer2Threshold = 3;

struct VsIn
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float4 colour : COLOR;
    [[vk::location(2)]] float2 uv : TEXCOORD0;
    [[vk::location(3)]] float2 uv2 : TEXCOORD1;
};

struct VsOut
{
    float4 position : SV_Position;
    float4 colour : COLOR0;
    float2 uv : TEXCOORD0;
    float selector : TEXCOORD1;
    float2 uv2 : TEXCOORD2;
};

[shader("vertex")]
VsOut vsMain(VsIn v)
{
    const float4 p = float4(v.position.xy, (push.flags & kDepth) != 0 ? v.position.z : 0.0, 1.0);
    VsOut o;
    o.position = float4(dot(p, push.column[0]), dot(p, push.column[1]), dot(p, push.column[2]),
                        dot(p, push.column[3]));
    // D3D9 shader model 1 colour outputs are clamped to 0..1.
    o.colour = saturate((push.flags & kVertexColour) != 0 ? v.colour : push.colour);
    o.uv = (push.flags & kTexGen) != 0 ? float2(dot(p, push.texGenS), dot(p, push.texGenT)) : v.uv;
    o.selector = saturate(v.position.z);
    o.uv2 = v.uv2;
    return o;
}

// D3D9's alpha test: the alpha as a byte against the reference.
bool passes(uint op, uint alpha, uint ref)
{
    switch (op)
    {
    case 0: return false;          // never
    case 1: return alpha < ref;    // less
    case 2: return alpha == ref;   // equal
    case 3: return alpha <= ref;   // lessEqual
    case 4: return alpha > ref;    // greater
    case 5: return alpha != ref;   // notEqual
    case 6: return alpha >= ref;   // greaterEqual
    default: return true;          // always
    }
}

[shader("fragment")]
float4 psMain(VsOut i) : SV_Target0
{
    float4 c = i.colour;
    if ((push.flags & kTexture) != 0)
    {
        float4 t = g_textures2D[push.texture].Sample(g_samplers[push.sampler], i.uv);
        const uint combine = (push.flags & kTexGen) != 0 ? 0 : asuint(push.texGenT.y);
        float4 t2 = float4(1.0);
        if (combine != 0)
            t2 = g_textures2D[asuint(push.texGenT.x)].Sample(g_samplers[push.sampler], i.uv2);
        if (combine == kLayer2Lerp)
            t = lerp(t, t2, push.texGenT.z);
        else if (combine == kLayer2Threshold)
            t = push.texGenT.z < saturate(i.uv.x) ? t2 : t;
        if ((push.flags & kSelector) != 0)
            c = float4(t.rgb * c.rgb * i.selector + c.rgb * (1.0 - i.selector), t.a * c.a);
        else
            c = t * c;
        if (combine == kLayer2MaskAlpha)
            c.a *= t2.a;
    }
    if (push.alphaTest != 0)
    {
        const uint alpha = uint(saturate(c.a) * 255.0 + 0.5);
        if (!passes((push.alphaTest >> 8) - 1, alpha, push.alphaTest & 0xFF))
            discard;
    }
    return c;
}
