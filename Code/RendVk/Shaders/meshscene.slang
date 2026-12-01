// rend-rewrite M3.5, M3.6, M3.11, M5.2, M5.4: meshes in the scene pass (GpuScene/GpuScene.h), the part every shading
// model's scene entry shares. Imported by those entries; no entry points of its own.
//
// It reads the GPU scene's records (their layouts must match GpuScene/GpuScene.cpp): the draw's
// instance and part, the instance's transforms and baked inputs, the part's material and the mesh's
// geometry. A draw's index arrives as its first instance (SV_VulkanInstanceID in the vertex stage;
// entries hand it to the fragment stage). It pulls a vertex through the bindless table and places
// it in the world (by the instance's transform, or by its joints for a jointed geometry, M3.11,
// and bent by the wind for a geometry with wind weights, M5.4), and where it was the frame before
// for the motion vectors (meshPreviousClip, M6.4),
// reads the instance's baked inputs and texture transforms, keeps the pixels of the draw's dither
// window (meshDithered, M5.2: the fade by size on screen and the crossfade between levels), and
// lights and blends a surface the model has evaluated (meshShade). A model's entry does the rest: it reads its own block, picks the texture
// coordinate sets the block names and evaluates its surface. Native (README, Rules).
module meshscene;

import bindless;
import frame;
import material;
import lighting;
import wind;
import decal;
import locallight;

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
    public uint dataBuffer;      // the instances' joints and texture transforms
    // The blended pipeline (M5.9): the sorted list's values, the record at each place, which a quad
    // draw (GpuScene.h, kQuadRecord) reads by its place
    public uint blendedValues;
    // The local views (M6.7, kLocalDepthPass): the faces' records (Lights/Blocks.h, LocalFace) at
    // this byte offset of this bindless buffer; a draw record's third word is its face
    public uint localFaces;
    public uint localFacesOffset;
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
    public uint4 header;  // x: the vertex buffer's bindless index; z: the first index of the mesh's
                          // range in its index block; w: that block's bindless index
    public float4 scale;  // position x, y, z; texture coordinates
    public MeshAttribute position;
    public MeshAttribute normal;
    public MeshAttribute tangent;  // w: the bitangent's sign
    public MeshAttribute texcoord[kMeshTexcoordSets];
    public MeshAttribute joints;            // up to four joint indices; stride 0: not jointed
    public MeshAttribute jointWeights;      // stride 0: the first joint alone
    public MeshAttribute textureTransform;  // x: the texture transform's index
    // x: the wind's bend weight, y: its flutter weight (metres per unit of strength), z: the
    // vertex's occlusion (M5.4, mesh::Usage::foliage); stride 0: no wind, occlusion 1
    public MeshAttribute foliage;
};

static const uint kMeshBytes = 272;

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
    public uint firstJoint;     // rows of the data buffer
    public uint jointCount;
    public uint firstTextureTransform;
    public uint textureTransformCount;
    public float sunVisibility;
    public float skyVisibility;
    public float3 tint;     // a linear RGB multiplier on the base colour (M5.6)
    public float ditherLo;  // the pixels kept: dither values in [ditherLo, ditherHi)
    public float ditherHi;
    public uint firstIndex;    // the part's indices, from the mesh's first index
    public int vertexOffset;
    public uint blendedModel;  // the model's blended function (blendedmodels.slang)
    public uint partFlags;     // kPart*
    public uint instanceFlags; // the instance's kInstance* flags
};

struct PartRecord
{
    uint mesh;
    uint material;
    uint firstIndex;
    uint indexCount;
    int vertexOffset;
    uint bin;
    uint blendedModel;
    uint flags;
};

// PartRecord::flags (GpuScene.cpp).
public static const uint kPartBlended = 1;
public static const uint kPartTwoSided = 2;
public static const uint kPartDecals = 4;  // the material takes decals (M5.8)
// The instance's flags (GpuScene.cpp, InstanceRecord::flags) that surfaces read.
public static const uint kInstanceWorldDecals = 16;  // it takes world decals (M5.8)

// The texture coordinates a model's blended function hands from the vertex stage to the fragment
// stage (blended.slang): up to four sets, two to a row.
public struct BlendedTexcoords
{
    public float4 uv01;
    public float4 uv23;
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
    uint firstJoint;
    uint jointCount;
    float4 bakedTransform;
    float4 bakedLight;
    uint firstTextureTransform;
    uint textureTransformCount;
    float sunVisibility;
    float skyVisibility;
    float4 boundsMin;  // world bounds; w is 1 when set (cull.slang)
    float4 boundsMax;
};

static const uint kInstanceBytes = 240;
static const uint kInstanceFlagsOffset = 224;
static const uint kInstanceTintOffset = 228;
static const uint kDrawRecordBytes = 16;
// Rows of the data buffer: a joint's transform and previous transform (columns), a texture
// transform's two rows.
static const uint kJointRows = 6;
static const uint kTextureTransformRows = 2;

public MeshDraw loadMeshDraw(MeshPush p, uint draw)
{
    const uint4 record = g_buffers[p.drawBuffer].Load<uint4>(p.drawOffset + draw * kDrawRecordBytes);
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
    d.firstJoint = tail.firstJoint;
    d.jointCount = tail.jointCount;
    d.firstTextureTransform = tail.firstTextureTransform;
    d.textureTransformCount = tail.textureTransformCount;
    d.sunVisibility = tail.sunVisibility;
    d.skyVisibility = tail.skyVisibility;
    d.tint = g_buffers[p.instanceBuffer].Load<float3>(record.x * kInstanceBytes + kInstanceTintOffset);
    d.ditherLo = asfloat(record.z);
    d.ditherHi = asfloat(record.w);
    d.firstIndex = part.firstIndex;
    d.vertexOffset = part.vertexOffset;
    d.blendedModel = part.blendedModel;
    d.partFlags = part.flags;
    d.instanceFlags = g_buffers[p.instanceBuffer].Load(record.x * kInstanceBytes + kInstanceFlagsOffset);
    return d;
}

public bool meshTwoSided(MeshDraw d)
{
    return (d.partFlags & kPartTwoSided) != 0;
}

// The vertex of corner `corner` of a draw without an index buffer (blended.slang): the part's index
// read through the bindless table from the mesh's index block (16-bit indices), plus its vertex
// offset.
public uint meshIndexedVertex(MeshDraw d, MeshGeometry g, uint corner)
{
    const uint at = (g.header.z + d.firstIndex + corner) * 2;
    const uint word = g_buffers[g.header.w].Load(at & ~3u);
    return uint(int((at & 2) != 0 ? word >> 16 : word & 0xFFFF) + d.vertexOffset);
}

// Whether the pixel at `position` (SV_Position) is outside the draw's dither window, so the entry
// discards it. The dither value is interleaved gradient noise over the pixel grid (Jimenez 2014):
// two draws with neighbouring windows cover each pixel once between them. Since M6.4 the pattern
// moves each frame while temporal anti-aliasing is on (the frame's dither offset, frame.slang), so
// the history averages a fade instead of keeping its pattern.
public bool meshDithered(MeshPush p, MeshDraw d, float4 position)
{
    if (d.ditherLo <= 0.0 && d.ditherHi >= 1.0)
        return false;
    const float2 at = floor(position.xy) + frameDitherOffset(p.frameBuffer, p.frameOffset);
    const float v = frac(52.9829189 * frac(dot(at, float2(0.06711056, 0.00583715))));
    return v < d.ditherLo || v >= d.ditherHi;
}

public MeshGeometry loadMeshGeometry(MeshPush p, uint mesh)
{
    return g_buffers[p.meshBuffer].Load<MeshGeometry>(mesh * kMeshBytes);
}

// The instance's world transform.
public MeshTransform loadMeshTransform(MeshPush p, uint instance)
{
    return g_buffers[p.instanceBuffer].Load<MeshTransform>(instance * kInstanceBytes);
}

// The instance's world transform the frame before (M6.4).
public MeshTransform loadMeshPreviousTransform(MeshPush p, uint instance)
{
    return g_buffers[p.instanceBuffer].Load<MeshTransform>(instance * kInstanceBytes + 48);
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
    public float occlusion;  // the geometry's per-vertex occlusion (M5.4), 1 for none
};

// Joint `j` of the draw's instance, or its transform the frame before when `previous` is set; `t`
// when the instance has no such joint.
MeshTransform loadJoint(MeshPush p, MeshDraw d, MeshTransform t, uint j, bool previous)
{
    if (j >= d.jointCount)
        return t;
    return g_buffers[p.dataBuffer].Load<MeshTransform>((d.firstJoint + j * kJointRows) * 16 + (previous ? 48 : 0));
}

// The transform that places `vertex`: the instance's, or for a jointed geometry the sum of its
// joints' transforms by their weights (an affine blend, normalised by the weights' sum). With
// `previous` the joints' transforms of the frame before, `t` then being the instance's.
MeshTransform vertexTransform(MeshPush p, MeshDraw d, MeshGeometry g, MeshTransform t, uint vertex,
                              bool previous = false)
{
    if (g.joints.stride == 0)
        return t;
    const uint4 joints = uint4(loadAttribute(g.header.x, g.joints, vertex));
    if (g.jointWeights.stride == 0)
        return loadJoint(p, d, t, joints.x, previous);
    const float4 w = loadAttribute(g.header.x, g.jointWeights, vertex);
    const float total = w.x + w.y + w.z + w.w;
    if (total <= 0.0)
        return loadJoint(p, d, t, joints.x, previous);
    MeshTransform blended;
    blended.column[0] = float4(0.0, 0.0, 0.0, 0.0);
    blended.column[1] = float4(0.0, 0.0, 0.0, 0.0);
    blended.column[2] = float4(0.0, 0.0, 0.0, 0.0);
    for (uint i = 0; i < 4; ++i)
    {
        const float weight = w[i] / total;
        if (weight <= 0.0)
            continue;
        const MeshTransform j = loadJoint(p, d, t, joints[i], previous);
        blended.column[0] += j.column[0] * weight;
        blended.column[1] += j.column[1] * weight;
        blended.column[2] += j.column[2] * weight;
    }
    return blended;
}

// `vertex` placed in the world by the draw's instance (`t` its transform).
public MeshVertex meshVertex(MeshPush push, MeshDraw d, MeshGeometry g, MeshTransform instance, uint vertex)
{
    const MeshTransform t = vertexTransform(push, d, g, instance, vertex);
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
    v.occlusion = 1.0;
    if (g.foliage.stride != 0)
    {
        // The wind (M5.4, wind.slang) bends the vertex about the instance's origin; its normal and
        // tangent are left as they were.
        const float4 foliage = loadAttribute(g.header.x, g.foliage, vertex);
        v.occlusion = foliage.z;
        const WindState w = loadFrame(push.frameBuffer, push.frameOffset).wind;
        const float3 origin = float3(instance.column[0].w, instance.column[1].w, instance.column[2].w);
        v.world = windDisplace(w, v.world, origin, v.normal, foliage.x, foliage.y, windPhase(origin));
    }
    return v;
}

// Where `vertex` was the frame before, in the last frame's clip space (M6.4, worldToPreviousClip):
// placed by the instance's and its joints' previous transforms and bent by the last frame's wind, as
// meshVertex placed it then. An entry hands it to its fragment stage for sceneMotion.
public float4 meshPreviousClip(MeshPush push, MeshDraw d, MeshGeometry g, uint vertex)
{
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const MeshTransform instance = loadMeshPreviousTransform(push, d.instance);
    const MeshTransform t = vertexTransform(push, d, g, instance, vertex, true);
    const float4 p = float4(loadAttribute(g.header.x, g.position, vertex).xyz * g.scale.xyz, 1.0);
    float3 world = float3(dot(p, t.column[0]), dot(p, t.column[1]), dot(p, t.column[2]));
    if (g.foliage.stride != 0)
    {
        float3 normal = float3(0.0, 1.0, 0.0);
        if (g.normal.stride != 0)
        {
            const float3 n = rotate(t, direction(g.normal, loadAttribute(g.header.x, g.normal, vertex)));
            if (dot(n, n) > 0.0)
                normal = normalize(n);
        }
        const float4 foliage = loadAttribute(g.header.x, g.foliage, vertex);
        const float3 origin = float3(instance.column[0].w, instance.column[1].w, instance.column[2].w);
        world = windDisplace(f.previousWind, world, origin, normal, foliage.x, foliage.y, windPhase(origin));
    }
    return worldToPreviousClip(f, world);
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

// Animated texture coordinates (Material/Standard.h, animationSet): set `set` of `vertex` plus its set
// `offsetSet` through the instance's texture transform the vertex names (identity for an index the
// instance does not have).
public float2 meshAnimatedTexcoord(MeshPush p, MeshDraw d, MeshGeometry g, uint set, uint offsetSet, uint vertex)
{
    const float2 base = meshTexcoord(g, set, vertex);
    const float2 offset = meshTexcoord(g, offsetSet, vertex);
    uint index = 0xFFFFFFFF;
    if (g.textureTransform.stride != 0)
        index = uint(loadAttribute(g.header.x, g.textureTransform, vertex).x);
    if (index >= d.textureTransformCount)
        return base + offset;
    const uint at = (d.firstTextureTransform + index * kTextureTransformRows) * 16;
    const float4 r0 = asfloat(g_buffers[p.dataBuffer].Load4(at));
    const float4 r1 = asfloat(g_buffers[p.dataBuffer].Load4(at + 16));
    return base + float2(dot(r0.xy, offset) + r0.z, dot(r1.xy, offset) + r1.z);
}

// The texture coordinates a material reads: set `set`, or animated (meshAnimatedTexcoord) when
// `offsetSet` names a set (kMeshNoSet: none).
public static const uint kMeshNoSet = 0xFF;
public float2 meshMaterialTexcoord(MeshPush p, MeshDraw d, MeshGeometry g, uint set, uint offsetSet, uint vertex)
{
    if (offsetSet == kMeshNoSet)
        return meshTexcoord(g, set, vertex);
    return meshAnimatedTexcoord(p, d, g, set, offsetSet, vertex);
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

// The pixel's colour for the scene pass: `s`, tinted by the instance, with the decals on it (M5.8)
// when its part's material takes them, lit by the frame's light with
// the baked inputs and the instance's visibility, alpha
// times the draw's opacity, premultiplied (what the blended pipelines expect; the others ignore
// alpha), through the air (frame.slang). The sun's share comes from the shadow function (M6.6,
// frame.slang's sunVisibility) at `pixel` (SV_Position's xy), with the baked shadow times the
// instance's sun visibility beyond the cascades. The local lights (M6.7) only where `localLit`: the
// culling draws an instance no listed light reaches with the entries that pass false (the "unlit"
// passes, Scene.h), which leave the light walk out of the pipeline.
public float4 meshShade(FrameConstants f, MeshDraw d, SurfaceInputs s, float3 world, float2 pixel, MeshBaked b,
                        bool localLit = true)
{
    SurfaceInputs lit = s;
    lit.occlusion *= b.occlusion * d.skyVisibility;
    // The instance's tint scales what the surface reflects and transmits, each kept within 1 and
    // the transmission within what reflection leaves.
    lit.baseColour = min(s.baseColour * d.tint, float3(1.0, 1.0, 1.0));
    lit.transmission = min(s.transmission * d.tint, max(1.0 - lit.baseColour * (1.0 - s.metalness), 0.0));
    // The decals on the pixel (M5.8), after the tint: a decal's colour is its own.
    if ((d.partFlags & kPartDecals) != 0)
        applyDecals(f, world, d.instance, (d.instanceFlags & kInstanceWorldDecals) != 0, lit);
    LightInputs li;
    li.shadow = sunVisibility(f, world, s.geometricNormal, pixel, b.shadow * d.sunVisibility);
    // The baked point light (the lightmaps') gives way to the local lights near the camera (M6.7).
    li.irradiance = b.irradiance * bakedLightShare(f, world);
    const float alpha = saturate(s.alpha * d.opacity);
    float3 colour = shade(f.light, lit, world, f.cameraPosition.xyz, li);
    if (localLit)
        colour += localLights(f, lit, world, pixel);
    return air(f, world, float4(colour * alpha, alpha));
}

// A local view's clip position for `world` (M6.7, GpuScene.h): the draw's face (its record's third
// word) projects it, and its slot's place in the atlas moves it there; `clipDistance` keeps the face's
// triangles inside the slot.
public float4 meshLocalClip(MeshPush p, uint draw, float3 world, out float4 clipDistance)
{
    const uint face = g_buffers[p.drawBuffer].Load(p.drawOffset + draw * kDrawRecordBytes + 8);
    const LocalFace lf = loadLocalFace(p.localFaces, p.localFacesOffset, face);
    float4 c = localFaceClip(lf, world);
    clipDistance = float4(c.w + c.x, c.w - c.x, c.w + c.y, c.w - c.y);
    c.xy = c.xy * (2.0 * lf.slot.xy) + (2.0 * lf.slot.zw - 1.0) * c.w;
    return c;
}

// The impostors' bake (M5.12, Impostor/Impostor.h, kBakePass): what a model's psBake entry writes
// for the surface it evaluated, unlit, into the atlas's two RGBA8 targets: the base colour
// (sRGB-encoded) with coverage 1 where the surface is (the cleared atlas holds 0 elsewhere), and
// the octahedral normal (the volume normal where the surface has one, which is what lights a crown),
// the depth (SV_Position.z of the bake's orthographic view, reverse-Z) and the transmission's share of
// the base colour, halved. impostorscene.slang decodes them.
public struct MeshBakeOut
{
    public float4 albedo : SV_Target0;
    public float4 normalDepth : SV_Target1;
};

public float3 meshLinearToSrgb(float3 c)
{
    const float3 low = c * 12.92;
    const float3 high = 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055;
    return select(c <= 0.0031308, low, high);
}

public float3 meshSrgbToLinear(float3 c)
{
    const float3 low = c / 12.92;
    const float3 high = pow((max(c, 0.0) + 0.055) / 1.055, 2.4);
    return select(c <= 0.04045, low, high);
}

// A unit vector into [0, 1]^2 (octahedral).
public float2 meshOctEncode(float3 n)
{
    float2 p = n.xz / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.y < 0.0)
        p = (1.0 - abs(p.yx)) * select(p >= 0.0, float2(1.0, 1.0), float2(-1.0, -1.0));
    return p * 0.5 + 0.5;
}

public float3 meshOctDecode(float2 e)
{
    float2 p = e * 2.0 - 1.0;
    const float y = 1.0 - abs(p.x) - abs(p.y);
    if (y < 0.0)
        p = (1.0 - abs(p.yx)) * select(p >= 0.0, float2(1.0, 1.0), float2(-1.0, -1.0));
    return normalize(float3(p.x, y, p.y));
}

public MeshBakeOut meshBake(SurfaceInputs s, float depth)
{
    MeshBakeOut o;
    o.albedo = float4(meshLinearToSrgb(saturate(s.baseColour)), 1.0);
    const float3 n = dot(s.volumeNormal, s.volumeNormal) > 0.0 ? s.volumeNormal : s.normal;
    const float base = s.baseColour.r + s.baseColour.g + s.baseColour.b;
    const float share = (s.transmission.r + s.transmission.g + s.transmission.b) / max(base, 1e-4);
    o.normalDepth = float4(meshOctEncode(normalize(n)), depth, saturate(0.5 * share));
    return o;
}
