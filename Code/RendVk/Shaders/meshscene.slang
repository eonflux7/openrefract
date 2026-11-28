// rend-rewrite M3.5, M3.6: meshes in the scene pass (GpuScene/GpuScene.h), the part every shading
// model's scene entry shares. Imported by those entries; no entry points of its own.
//
// It reads the GPU scene's records (their layouts must match GpuScene/GpuScene.cpp): the draw's
// instance and part, the instance's transforms and baked inputs, the part's material and the mesh's
// geometry. A draw's index arrives as its first instance (SV_VulkanInstanceID in the vertex stage;
// entries hand it to the fragment stage). It pulls a vertex through the bindless table and places
// it in the world, reads the instance's baked inputs, and lights and blends a surface the model has
// evaluated (meshShade). A model's entry does the rest: it reads its own block, picks the texture
// coordinate sets the block names and evaluates its surface. Native (README, Rules).
module meshscene;

import bindless;
import frame;
import material;
import lighting;

// Each entry declares `[[vk::push_constant]] ConstantBuffer<MeshPush> push;`.
public struct MeshPush
{
    public uint frameBuffer;
    public uint frameOffset;
    public uint meshBuffer;      // the scene's tables, as bindless buffer indices
    public uint partBuffer;
    public uint instanceBuffer;
    public uint drawBuffer;      // the frame's draw records, from byte drawOffset
    public uint drawOffset;
    public uint materialBuffer;  // material::buffer()
};

public static const uint kMeshTexcoordSets = 8;

public struct MeshAttribute
{
    public uint offset;
    public uint stride;
    public uint type;
    public uint pad;
};

public struct MeshGeometry
{
    public uint4 header;  // x: the vertex buffer's bindless index
    public float4 scale;  // position x, y, z; texture coordinates
    public MeshAttribute position;
    public MeshAttribute normal;
    public MeshAttribute tangent;  // w: the bitangent's sign
    public MeshAttribute texcoord[kMeshTexcoordSets];
};

public struct MeshTransform
{
    public float4 column[3];
};

public static const uint kMeshNoChannel = 0xFF;

// One draw, gathered from its records: the instance and its mesh, the part's material, and the
// instance's opacity and baked inputs.
public struct MeshDraw
{
    public uint instance;
    public uint mesh;
    public uint material;       // the instance's row address
    public uint bakedTexture;   // 0: none
    public float opacity;
    public uint bakedSet;
    public uint bakedChannels;  // occlusion, shadow, light channel in bits 0-7, 8-15, 16-23
    public float4 bakedTransform;
    public float4 bakedLight;   // rgb: lux per unit of the light channel
};

struct PartRecord
{
    uint mesh;
    uint material;
    uint firstIndex;
    uint indexCount;
    int vertexOffset;
    uint pad[3];
};

// The instance record past its two transforms (byte 96).
struct InstanceTail
{
    uint mesh;
    uint variant;
    uint bakedTexture;
    uint bakedSet;
    uint bakedChannels;
    float opacity;
    uint pad[2];
    float4 bakedTransform;
    float4 bakedLight;
};

static const uint kInstanceBytes = 160;

public MeshDraw loadMeshDraw(MeshPush p, uint draw)
{
    const uint2 record = g_buffers[p.drawBuffer].Load<uint2>(p.drawOffset + draw * 8);
    const PartRecord part = g_buffers[p.partBuffer].Load<PartRecord>(record.y * 32);
    const InstanceTail tail = g_buffers[p.instanceBuffer].Load<InstanceTail>(record.x * kInstanceBytes + 96);
    MeshDraw d;
    d.instance = record.x;
    d.mesh = part.mesh;
    d.material = part.material;
    d.bakedTexture = tail.bakedTexture;
    d.opacity = tail.opacity;
    d.bakedSet = tail.bakedSet;
    d.bakedChannels = tail.bakedChannels;
    d.bakedTransform = tail.bakedTransform;
    d.bakedLight = tail.bakedLight;
    return d;
}

public MeshGeometry loadMeshGeometry(MeshPush p, uint mesh)
{
    return g_buffers[p.meshBuffer].Load<MeshGeometry>(mesh * 208);
}

// The instance's world transform; its previous one is at byte 48 (motion vectors, M6).
public MeshTransform loadMeshTransform(MeshPush p, uint instance)
{
    return g_buffers[p.instanceBuffer].Load<MeshTransform>(instance * kInstanceBytes);
}

float4 loadAttribute(uint buffer, MeshAttribute a, uint vertex)
{
    if (a.stride == 0)
        return float4(0.0, 0.0, 0.0, 1.0);
    return loadElement(buffer, a.offset + vertex * a.stride, a.type);
}

// A direction stored in an unsigned type (a colour or unsigned bytes) is biased: v * 2 - 1.
float3 direction(MeshAttribute a, float4 v)
{
    if (a.type == kElementColour || a.type == kElementUbyte4n)
        return v.xyz * 2.0 - 1.0;
    return v.xyz;
}

float3 rotate(MeshTransform t, float3 v)
{
    return float3(dot(v, t.column[0].xyz), dot(v, t.column[1].xyz), dot(v, t.column[2].xyz));
}

// A vertex in world space. `tangent.w` is the bitangent's sign (SurfacePoint, material.slang), 0 for
// a geometry without tangents.
public struct MeshVertex
{
    public float3 world;
    public float3 normal;
    public float4 tangent;
};

public MeshVertex meshVertex(MeshGeometry g, MeshTransform t, uint vertex)
{
    const float4 p = float4(loadAttribute(g.header.x, g.position, vertex).xyz * g.scale.xyz, 1.0);
    MeshVertex v;
    v.world = float3(dot(p, t.column[0]), dot(p, t.column[1]), dot(p, t.column[2]));
    v.normal = float3(0.0, 1.0, 0.0);
    if (g.normal.stride != 0)
    {
        const float3 n = rotate(t, direction(g.normal, loadAttribute(g.header.x, g.normal, vertex)));
        if (dot(n, n) > 0.0)
            v.normal = normalize(n);
    }
    v.tangent = float4(0.0, 0.0, 0.0, 0.0);
    if (g.tangent.stride != 0)
    {
        const float4 raw = loadAttribute(g.header.x, g.tangent, vertex);
        const float3 tangent = rotate(t, direction(g.tangent, raw));
        if (dot(tangent, tangent) > 0.0)
            v.tangent = float4(normalize(tangent), raw.w < 0.0 ? -1.0 : 1.0);
    }
    return v;
}

// An interpolated MeshVertex tangent as SurfacePoint takes it: w back to a sign, 0 (no tangent)
// where the vertices had none.
public float4 meshTangent(float4 interpolated)
{
    const float w = interpolated.w > 0.0 ? 1.0 : interpolated.w < 0.0 ? -1.0 : 0.0;
    return float4(interpolated.xyz, w);
}

public bool meshHasTexcoord(MeshGeometry g, uint set)
{
    return set < kMeshTexcoordSets && g.texcoord[set].stride != 0;
}

// Texture coordinate set `set` of `vertex`, scaled; 0, 0 for a set the geometry does not have.
public float2 meshTexcoord(MeshGeometry g, uint set, uint vertex)
{
    if (!meshHasTexcoord(g, set))
        return float2(0.0, 0.0);
    return loadAttribute(g.header.x, g.texcoord[set], vertex).xy * g.scale.w;
}

// The baked inputs' texture coordinates of `vertex`, placed by the draw's transform.
public float2 meshBakedUv(MeshDraw d, MeshGeometry g, uint vertex)
{
    return meshTexcoord(g, d.bakedSet, vertex) * d.bakedTransform.xy + d.bakedTransform.zw;
}

// Whether the draw has baked inputs: a texture and a geometry with their set.
public bool meshHasBaked(MeshDraw d, MeshGeometry g)
{
    return d.bakedTexture != 0 && meshHasTexcoord(g, d.bakedSet);
}

public struct MeshBaked
{
    public float occlusion;
    public float shadow;
    public float3 irradiance;  // lux
};

float channel(float4 texel, uint c)
{
    return c == 0 ? texel.r : c == 1 ? texel.g : c == 2 ? texel.b : texel.a;
}

// The baked inputs at `uv` (meshBakedUv), or none (occlusion and shadow 1, no light) when `present`
// is false. Sampled with the lighting's linear, clamped sampler.
public MeshBaked meshBaked(FrameConstants f, MeshDraw d, bool present, float2 uv)
{
    MeshBaked b;
    b.occlusion = 1.0;
    b.shadow = 1.0;
    b.irradiance = float3(0.0, 0.0, 0.0);
    if (!present)
        return b;
    const float4 texel = g_textures2D[d.bakedTexture].Sample(g_samplers[f.light.params.x], uv);
    const uint occlusion = d.bakedChannels & 0xFF;
    const uint shadow = (d.bakedChannels >> 8) & 0xFF;
    const uint light = (d.bakedChannels >> 16) & 0xFF;
    if (occlusion != kMeshNoChannel)
        b.occlusion = channel(texel, occlusion);
    if (shadow != kMeshNoChannel)
        b.shadow = channel(texel, shadow);
    if (light != kMeshNoChannel)
        b.irradiance = d.bakedLight.rgb * channel(texel, light);
    return b;
}

// The pixel's colour for the scene pass: `s` lit by the frame's light with the baked inputs, alpha
// times the draw's opacity, premultiplied (what the blended pipelines expect; the others ignore
// alpha).
public float4 meshShade(FrameConstants f, MeshDraw d, SurfaceInputs s, float3 world, MeshBaked b)
{
    SurfaceInputs lit = s;
    lit.occlusion *= b.occlusion;
    LightInputs li;
    li.shadow = b.shadow;
    li.irradiance = b.irradiance;
    const float alpha = saturate(s.alpha * d.opacity);
    return float4(shade(f.light, lit, world, f.cameraPosition.xyz, li) * alpha, alpha);
}
