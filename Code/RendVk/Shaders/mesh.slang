// rend-rewrite M2.7, M2.8: the world's queued meshes (Queue/Queue.cpp). One shader for every
// material: the vertex shader pulls the geometry's vertices through the bindless table, places them
// with the draw's transform and lights them with the frame's sun and sky; the pixel shader
// composites the material's texture layers and applies the light, with the draw's baked lightmap.
//
// Lighting (queue::Lighting) follows the retail shaders' formulas, in gamma space as the content is
// tuned for, and the result is converted to linear: static meshes as RaShaderSTM's vertex-lit
// path (the sun's N.L gated by the lightmap's green channel, the sky term (1 - N.L / 5) times 0.65
// scaled by its blue channel, the baked point lights by its red channel), leaves as RaShaderLeaf,
// trunks as RaShaderTrunkSTMDetail. Every model draws twice the light times the material colour.
// Normal, specular and glow maps, shadows, fog and dynamic point lights are not drawn (M4).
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

// Queue.h, Lighting.
static const uint kLightingStaticMesh = 0;
static const uint kLightingLeaf = 1;
static const uint kLightingTrunk = 2;

struct Material
{
    uint features;
    uint sampler;
    float alphaRef;
    uint lighting;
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
    uint lightmap;          // bindless 2D texture; 0 for none
    uint lightmapSet;
    float lightScale;
    uint pad;
    float4 lightmapOffset;  // uv * xy + zw
};

DrawRecord loadDraw()
{
    return g_buffers[push.tableBuffer].Load<DrawRecord>(push.drawOffset + push.draw * 48);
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
    float2 uvLightmap : TEXCOORD4;
    // static meshes: the sun's N.L light and the sky term; trees: the whole light
    float3 sun : SUN;
    float3 sky : SKY;
    nointerpolation uint material : MATERIAL;
    nointerpolation uint lightmap : LIGHTMAP;
    nointerpolation float opacity : OPACITY;
};

// The vertex normal in world space. Packed normals stored as colours are unsigned (n * 2 - 1, as
// retail's NormalUnpack); DEC3N and float normals are signed.
float3 worldNormal(Geometry g, Transform t, uint vertex)
{
    if (g.normal.stride == 0)
        return float3(0.0, 1.0, 0.0);
    float3 n = loadAttribute(g.header.x, g.normal, vertex).xyz;
    if (g.normal.type == kElementColour)
        n = n * 2.0 - 1.0;
    const float3 w = float3(dot(n, t.column[0].xyz), dot(n, t.column[1].xyz), dot(n, t.column[2].xyz));
    const float length2 = dot(w, w);
    return length2 > 0.0 ? w * rsqrt(length2) : float3(0.0, 1.0, 0.0);
}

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

    // The lightmap: none if the draw has no texture or the geometry no such coordinate set.
    o.lightmap = 0;
    o.uvLightmap = float2(0.0, 0.0);
    if (d.lightmap != 0 && g.texcoord[min(d.lightmapSet, kTexcoordSets - 1)].stride != 0)
    {
        o.lightmap = d.lightmap;
        o.uvLightmap = texcoord(g, d.lightmapSet, vertex) * d.lightmapOffset.xy + d.lightmapOffset.zw;
    }

    const float3 n = worldNormal(g, t, vertex);
    const float nDotL = dot(n, -f.sunDirection.xyz);
    if (m.lighting == kLightingLeaf)
    {
        o.sun = f.treeSunColour.rgb * (d.lightScale * d.lightScale) * saturate((nDotL + 0.6) / 1.4) +
                f.treeAmbientColour.rgb * d.lightScale;
        o.sky = float3(0.0, 0.0, 0.0);
    }
    else if (m.lighting == kLightingTrunk)
    {
        o.sun = f.sunColour.rgb * (d.lightScale * d.lightScale) * saturate(nDotL) + f.skyColour.rgb * d.lightScale;
        o.sky = float3(0.0, 0.0, 0.0);
    }
    else
    {
        o.sun = f.sunColour.rgb * saturate(nDotL);
        o.sky = f.skyColour.rgb * (0.65 * (1.0 - saturate(nDotL * 0.2)));
    }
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
    if (m.lighting == kLightingLeaf)
        colour.a = saturate(colour.a * 2.0);  // RaShaderLeaf's alpha: the texture's doubled
    if ((m.features & kFeatureAlphaTest) != 0 && colour.a < m.alphaRef)
        discard;

    float3 light = i.sun;
    if (m.lighting == kLightingStaticMesh)
    {
        // The lightmap's channels: baked point lights, sun visibility, sky visibility.
        float3 lightmap = float3(0.0, 1.0, 1.0);
        if (i.lightmap != 0)
            lightmap = g_textures2D[i.lightmap].Sample(g_samplers[m.sampler], i.uvLightmap).rgb;
        const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
        light = i.sky * lightmap.b + i.sun * lightmap.g + f.pointColour.rgb * lightmap.r;
    }
    colour.rgb *= 2.0 * light;
    const FrameConstants frame = loadFrame(push.frameBuffer, push.frameOffset);
    return float4(toLinear(max(colour.rgb, 0.0)) * frame.retail.x, colour.a);
}
