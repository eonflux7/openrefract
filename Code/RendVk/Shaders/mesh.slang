// rend-rewrite M2.7: the world's queued meshes (Queue/Queue.cpp). One shader for every material:
// the vertex shader pulls the geometry's vertices through the bindless table and places them with
// the draw's transform; the pixel shader composites the material's texture layers. Lighting is
// M2.8; this draws the material's base colour, unlit.
//
// The records live in one transient buffer, at the offsets the push constants give; their layouts
// must match Queue.cpp.
import bindless;
import frame;

struct Push
{
    uint frameBuffer;
    uint frameOffset;
    uint tableBuffer;
    uint geometryOffset;
    uint materialOffset;
    uint transformOffset;
    uint drawOffset;
    uint draw;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

// Queue.cpp, AttributeRecord.
struct Attribute
{
    uint offset;
    uint stride;
    uint type;
    uint pad;
};

static const uint kTexcoordSets = 6;

struct Geometry
{
    uint4 header;     // x: the vertex buffer's bindless index
    float4 scale;     // position x, y, z; texture coordinates
    Attribute position;
    Attribute normal;
    Attribute texcoord[kTexcoordSets];
};

// Queue.h, Feature.
static const uint kFeatureBase = 1u << 0;
static const uint kFeatureDetail = 1u << 1;
static const uint kFeatureDirt = 1u << 2;
static const uint kFeatureCrack = 1u << 3;
static const uint kFeatureAlphaTest = 1u << 4;
static const uint kFeatureTextureAlpha = 1u << 5;

struct Material
{
    uint features;
    uint sampler;
    float alphaRef;
    uint pad;
    uint4 textures;  // base, detail, dirt, crack
    uint4 texcoord;  // their texture coordinate sets
};

struct Transform
{
    float4 column[3];
};

struct DrawRecord
{
    uint geometry;
    uint material;
    uint transform;
    float opacity;
};

DrawRecord loadDraw()
{
    return g_buffers[push.tableBuffer].Load<DrawRecord>(push.drawOffset + push.draw * 16);
}

Geometry loadGeometry(uint index)
{
    return g_buffers[push.tableBuffer].Load<Geometry>(push.geometryOffset + index * 160);
}

Material loadMaterial(uint index)
{
    return g_buffers[push.tableBuffer].Load<Material>(push.materialOffset + index * 48);
}

Transform loadTransform(uint index)
{
    return g_buffers[push.tableBuffer].Load<Transform>(push.transformOffset + index * 48);
}

float4 loadAttribute(uint buffer, Attribute a, uint vertex)
{
    if (a.stride == 0)
        return float4(0.0, 0.0, 0.0, 1.0);
    return loadElement(buffer, a.offset + vertex * a.stride, a.type);
}

struct VsOut
{
    float4 position : SV_Position;
    float2 uvBase : TEXCOORD0;
    float2 uvDetail : TEXCOORD1;
    float2 uvDirt : TEXCOORD2;
    float2 uvCrack : TEXCOORD3;
    nointerpolation uint material : MATERIAL;
    nointerpolation float opacity : OPACITY;
};

float2 texcoord(Geometry g, uint set, uint vertex)
{
    return loadAttribute(g.header.x, g.texcoord[min(set, kTexcoordSets - 1)], vertex).xy * g.scale.w;
}

[shader("vertex")]
VsOut vsMain(uint vertex : SV_VulkanVertexID)
{
    const DrawRecord d = loadDraw();
    const Geometry g = loadGeometry(d.geometry);
    const Material m = loadMaterial(d.material);
    const Transform t = loadTransform(d.transform);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);

    const float4 p = float4(loadAttribute(g.header.x, g.position, vertex).xyz * g.scale.xyz, 1.0);
    const float3 world = float3(dot(p, t.column[0]), dot(p, t.column[1]), dot(p, t.column[2]));

    VsOut o;
    o.position = worldToClip(f, world);
    o.uvBase = texcoord(g, m.texcoord.x, vertex);
    o.uvDetail = texcoord(g, m.texcoord.y, vertex);
    o.uvDirt = texcoord(g, m.texcoord.z, vertex);
    o.uvCrack = texcoord(g, m.texcoord.w, vertex);
    o.material = d.material;
    o.opacity = d.opacity;
    return o;
}

float4 sampleLayer(Material m, uint texture, float2 uv)
{
    return g_textures2D[texture].Sample(g_samplers[m.sampler], uv);
}

// The sRGB transfer function, inverted: content colours are authored in gamma space, the scene is
// linear.
float3 toLinear(float3 c)
{
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

[shader("fragment")]
float4 psMain(VsOut i) : SV_Target0
{
    const Material m = loadMaterial(i.material);
    float4 colour = float4(1.0, 1.0, 1.0, 1.0);
    if ((m.features & kFeatureBase) != 0)
        colour = sampleLayer(m, m.textures.x, i.uvBase);
    if ((m.features & kFeatureDetail) != 0)
        colour *= sampleLayer(m, m.textures.y, i.uvDetail);
    if ((m.features & kFeatureDirt) != 0)
        colour.rgb *= sampleLayer(m, m.textures.z, i.uvDirt).rgb;
    if ((m.features & kFeatureCrack) != 0)
    {
        const float4 crack = sampleLayer(m, m.textures.w, i.uvCrack);
        colour.rgb = lerp(colour.rgb, crack.rgb, crack.a);
    }
    colour.a = (m.features & kFeatureTextureAlpha) != 0 ? colour.a * i.opacity : i.opacity;
    if ((m.features & kFeatureAlphaTest) != 0 && colour.a < m.alphaRef)
        discard;
    return float4(toLinear(colour.rgb), colour.a);
}
