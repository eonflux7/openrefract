// rend-rewrite M2.9: the terrain (Terrain/Terrain.cpp). One pass for the patches where retail draws
// the lightmap into a light target and then one colour pass per detail layer; the surrounding
// patches out to the horizon in a pass of their own after the world queues.
//
// The formulas are retail's (TerrainShader_Shared.fx, TerrainShader_Hi.fx, the high quality), in
// gamma space as the content is tuned for, and the result is converted to linear:
// - position: the patch grid's column and row times the primary scale plus the patch origin, the
//   height times its y scale, less the geomorph (geoMorphPosition: the LOD's morph delta blended in
//   by the camera distance, plus the border code's delta always);
// - light: the lightmap's sun visibility (green) times twice the terrain's sun colour plus its sky
//   visibility (blue) times the GI colour (ZFillLightmap, then the colour passes' 2 * a * sun + rgb);
// - colour: colour map times light times 2 times the low-detail term (the low-detail texture on
//   three planes, by the patch's low-detail component map), and at LOD 0 the detail layers: each
//   weighted by its channel of the patch's detail maps, faded to 1 as the geomorph blends towards
//   LOD 1 (FullDetail, FullDetailMounten for plane-mapped layers). Retail adds the layers up in one
//   blended pass each; here they are summed in the shader.
// - the ring: colour map times 4 times the low-detail term, unlit (Shared_PS_STNormal).
// Not drawn: point lights, dynamic shadows and fog (M4), the environment-mapped layers' reflection
// (drawn as plain layers), the underwater tint and layer (water, M3).
//
// The records live in one transient buffer, at the offsets the push constants give; their layouts
// must match Terrain.cpp.
import bindless;
import frame;

struct Push
{
    uint frameBuffer;
    uint frameOffset;
    uint tableBuffer;
    uint globalsOffset;
    uint recordsOffset;
    uint index;  // the patch or ring patch
    uint lod;
    uint pad;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

static const uint kDetailLayers = 6;

// Terrain.cpp, GlobalsRecord.
struct Globals
{
    float4 scale;           // primary x, y, z; patch size
    float4 secondaryScale;  // x, y, z
    float4 camera;          // x, y, z; height above the terrain plus 1
    float4 morphLimits[3];  // per LOD: xy
    float4 morphSelector[3];
    float4 morphAdder[9];   // [LOD * 3 + border code]
    float4 farTiling;
    float4 ringFarTiling;
    uint4 header;           // base grid buffer, its offset, compact, the low-detail texture
    uint4 samplers;         // clamp, wrap; z: the ring's halves
    uint4 detailTexture[kDetailLayers];  // texture, side texture, plane-mapped
    float4 detailTiling[kDetailLayers];
};

// Terrain.cpp, PatchRecord.
struct PatchRecord
{
    uint4 vertices;  // buffer, offset, stride, detail layers
    float4 origin;   // x, z
    uint4 textures;  // colour map, lightmap, low-detail component map, detail map 0
    uint4 textures2; // detail map 1
};

// Terrain.cpp, RingRecord.
struct RingRecord
{
    uint4 vertices;  // buffer, heights' offset, normals' offset, normal stride
    uint4 grid;      // buffer, offset, stride
    float4 rowX;     // world x = dot(float3(x, z, 1), rowX.xyz)
    float4 rowZ;
    uint4 textures;  // colour map, low-detail component map
};

Globals loadGlobals()
{
    return g_buffers[push.tableBuffer].Load<Globals>(push.globalsOffset);
}

PatchRecord loadPatch()
{
    return g_buffers[push.tableBuffer].Load<PatchRecord>(push.recordsOffset + push.index * 64);
}

RingRecord loadRing()
{
    return g_buffers[push.tableBuffer].Load<RingRecord>(push.recordsOffset + push.index * 80);
}

// The four bytes of a D3DCOLOR element as D3D9 reads them: x is the third byte, y the second, z the
// first, w the fourth.
uint3 colourBytes(uint u)
{
    return uint3((u >> 16) & 0xFF, (u >> 8) & 0xFF, u & 0xFF);
}

// The three planes' weights from a normal (vBlendMod 0.2, 0.5, 0.2).
float3 planeWeights(float3 n)
{
    const float3 b = saturate(abs(n) - float3(0.2, 0.5, 0.2));
    const float total = b.x + b.y + b.z;
    return total > 0.0 ? b / total : float3(0.0, 1.0, 0.0);
}

float4 sampleClamp(Globals g, uint texture, float2 uv)
{
    return g_textures2D[texture].Sample(g_samplers[g.samplers.x], uv);
}

float4 sampleWrap(Globals g, uint texture, float2 uv)
{
    return g_textures2D[texture].Sample(g_samplers[g.samplers.y], uv);
}

// A texture's coordinate for the grid position `uv` (0 to 1 over the patch) that puts the patch's
// edge on its outer texels' centres, as colorlighttex and detailtex do: uv * (w - 1) / w + 1 / 2w.
float2 texelCentred(uint texture, float2 uv)
{
    uint w, h;
    g_textures2D[texture].GetDimensions(w, h);
    const float width = max(float(w), 1.0);
    return uv * ((width - 1.0) / width) + 0.5 / width;
}

// The low-detail term: the terrain's low-detail texture on three planes, scaled by the patch's
// component map (x: the top plane's detail, z: the vertical planes'), times 4.
float lowDetail(Globals g, float4 component, float topFade, float2 top, float2 sideX, float2 sideZ, float3 weights)
{
    const uint t = g.header.w;
    const float4 yPlane = sampleWrap(g, t, top);
    const float4 xPlane = sampleWrap(g, t, sideX);
    const float4 zPlane = sampleWrap(g, t, sideZ);
    const float mountain = xPlane.y * weights.x + yPlane.x * weights.y + zPlane.y * weights.z;
    return lerp(0.5, yPlane.z, component.x * topFade) * 4.0 * lerp(0.5, mountain, component.z);
}

// The sRGB transfer function, inverted: content colours are authored in gamma space, the scene is
// linear.
float3 toLinear(float3 c)
{
    return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4));
}

struct PatchOut
{
    float4 position : SV_Position;
    float3 world : WORLD;
    float2 grid : GRID;        // column and row over the patch size: 0 to 1 across the patch
    float3 weights : WEIGHTS;  // the three planes'
    float morph : MORPH;       // the geomorph's blend towards the next LOD
};

[shader("vertex")]
PatchOut vsPatch(uint vertex : SV_VulkanVertexID)
{
    const Globals g = loadGlobals();
    const PatchRecord p = loadPatch();
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const ByteAddressBuffer vb = g_buffers[p.vertices.x];
    const uint base = p.vertices.y + vertex * p.vertices.z;

    uint grid;
    uint offset;  // of the height in the patch's vertex
    if (g.header.z != 0)
    {
        grid = g_buffers[g.header.x].Load(g.header.y + vertex * 4);
        offset = 0;
    }
    else
    {
        grid = vb.Load(base);
        offset = 4;
    }
    const float height = asfloat(vb.Load(base + offset));
    const float3 delta = asfloat(vb.Load3(base + offset + 4));
    const uint normalWord = vb.Load(base + offset + 16);

    const uint3 cell = colourBytes(grid);  // column, row, border code
    float3 world;
    world.x = float(cell.x) * g.scale.x + p.origin.x;
    world.z = float(cell.y) * g.scale.z + p.origin.y;
    world.y = height * g.scale.y;

    // geoMorphPosition: the camera's vector with its height above the terrain in y.
    const uint lod = min(push.lod, 2u);
    const float3 toCamera = float3(g.camera.x - world.x, g.camera.w - 1.0, g.camera.z - world.z);
    const float morph = saturate(dot(toCamera, toCamera) * g.morphLimits[lod].x - g.morphLimits[lod].y);
    const uint border = min(cell.z, 2u);
    world.y -= dot(g.morphSelector[lod], float4(delta, 1.0)) * morph + dot(g.morphAdder[lod * 3 + border].xyz, delta);

    const float3 normal = float3(colourBytes(normalWord)) / 255.0 * 2.0 - 1.0;

    PatchOut o;
    o.position = worldToClip(f, world);
    o.world = world;
    o.grid = float2(cell.xy) / g.scale.w;
    o.weights = planeWeights(normal);
    o.morph = morph;
    return o;
}

[shader("fragment")]
float4 psPatch(PatchOut i) : SV_Target0
{
    const Globals g = loadGlobals();
    const PatchRecord p = loadPatch();
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);

    // The colour map and the lightmap at the lightmap's texel centres (colorlighttex).
    const float2 lightUv = texelCentred(p.textures.y, i.grid);
    const float3 colour = sampleClamp(g, p.textures.x, lightUv).rgb;
    const float4 lightmap = sampleClamp(g, p.textures.y, lightUv);
    const float3 light = 2.0 * lightmap.g * f.terrainSunColour.rgb + lightmap.b * f.terrainGIColour.rgb;

    // The planes' texture coordinates (TerrainShader_Hi.fx: xPlane, yPlane, zPlane).
    const float vertical = i.world.y * -0.0061514801;  // vTexScale.y
    const float2 top = i.grid;
    const float2 sideX = float2(i.grid.y, vertical);
    const float2 sideZ = float2(i.grid.x, vertical);

    const uint layers = p.vertices.w;
    const uint componentMap = layers != 0 ? p.textures.w : p.textures.z;
    const float2 componentUv = texelCentred(componentMap, i.grid);  // detailtex
    const float4 component = sampleClamp(g, p.textures.z, componentUv);
    const float4 far = g.farTiling;
    const bool lod0 = push.lod == 0 && layers != 0;
    const float topFade = lod0 ? 0.5 + 0.5 * i.morph : 1.0;
    const float low = lowDetail(g, component, topFade, top * far.z, sideX * far.xy + float2(0.0, far.w),
                                sideZ * far.xy + float2(0.0, far.w), i.weights);

    float3 detailColour = float3(1.0, 1.0, 1.0);
    if (lod0)
    {
        const float4 maps[2] = { sampleClamp(g, p.textures.w, componentUv), sampleClamp(g, p.textures2.x, componentUv) };
        detailColour = float3(0.0, 0.0, 0.0);
        for (uint l = 0; l < kDetailLayers; ++l)
        {
            if ((layers & (1u << l)) == 0)
                continue;
            // Layer l's weight: channel b, g, r of detail map l / 3 for l % 3 = 0, 1, 2.
            const float4 map = maps[l / 3];
            const uint channel = l % 3;
            const float weight = channel == 0 ? map.b : (channel == 1 ? map.g : map.r);
            const uint4 t = g.detailTexture[l];
            const float4 tiling = g.detailTiling[l];
            float3 d = sampleWrap(g, t.x, top * tiling.z).rgb;
            if (t.z != 0)
            {
                const float3 x = sampleWrap(g, t.y, sideX * tiling.xy + float2(0.0, tiling.w)).rgb;
                const float3 z = sampleWrap(g, t.y, sideZ * tiling.xy + float2(0.0, tiling.w)).rgb;
                d = x * i.weights.x + d * i.weights.y + z * i.weights.z;
            }
            detailColour += weight * lerp(2.0 * d, float3(1.0, 1.0, 1.0), i.morph);
        }
    }
    const float3 result = colour * light * 2.0 * low * detailColour;
    return float4(toLinear(max(result, 0.0)) * f.retail.x, 1.0);
}

struct RingOut
{
    float4 position : SV_Position;
    float2 uv : UV;            // the ring grid's texture coordinate
    float2 top : TOP;          // the low-detail texture's planes
    float2 sideX : SIDEX;
    float2 sideZ : SIDEZ;
    float3 weights : WEIGHTS;
};

[shader("vertex")]
RingOut vsRing(uint vertex : SV_VulkanVertexID)
{
    const Globals g = loadGlobals();
    const RingRecord r = loadRing();
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const bool halves = g.samplers.z != 0;

    const ByteAddressBuffer gb = g_buffers[r.grid.x];
    const uint gridAddress = r.grid.y + vertex * r.grid.z;
    const uint xz = gb.Load(gridAddress);
    const float2 local = float2(int(xz << 16) >> 16, int(xz) >> 16);  // short2
    const float2 uv = halves ? unpackHalf2x16ToFloat(gb.Load(gridAddress + 4)) : asfloat(gb.Load2(gridAddress + 4));

    const ByteAddressBuffer vb = g_buffers[r.vertices.x];
    const float height = asfloat(vb.Load(r.vertices.y + vertex * 4));
    const uint normalAddress = r.vertices.z + vertex * r.vertices.w;
    const float3 normal = halves ? float3(unpackHalf2x16ToFloat(vb.Load(normalAddress)), unpackHalf2x16ToFloat(vb.Load(normalAddress + 4)).x)
                                 : asfloat(vb.Load3(normalAddress));

    float3 world;
    world.x = dot(float3(local, 1.0), r.rowX.xyz);
    world.z = dot(float3(local, 1.0), r.rowZ.xyz);
    world.y = height * g.secondaryScale.y;

    // Shared_VS_STNormal: vSTTexScale = (1 / patch size / secondary x, secondary y * 400 * 1.53787e-5).
    const float across = 1.0 / g.scale.w / g.secondaryScale.x;
    const float vertical = -(height * g.secondaryScale.y * 400.0 * 0.0000153787);
    const float4 far = g.ringFarTiling;

    RingOut o;
    o.position = worldToClip(f, world);
    o.uv = uv;
    o.top = float2(world.x, world.z) * across * far.z;
    o.sideX = float2(world.z * across, vertical) * far.xy + float2(0.0, far.w);
    o.sideZ = float2(world.x * across, vertical) * far.xy + float2(0.0, far.w);
    o.weights = planeWeights(normal);
    return o;
}

[shader("fragment")]
float4 psRing(RingOut i) : SV_Target0
{
    const Globals g = loadGlobals();
    const RingRecord r = loadRing();
    const float3 colour = sampleClamp(g, r.textures.x, texelCentred(r.textures.x, i.uv)).rgb;
    const float4 component = sampleClamp(g, r.textures.y, texelCentred(r.textures.y, i.uv));
    const float low = lowDetail(g, component, 1.0, i.top, i.sideX, i.sideZ, i.weights);
    // Shared_PS_STNormal: lerp(0.5, top, c.x) * lerp(0.5, mountain, c.z) * colour * 4; lowDetail
    // has the 4 already.
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    return float4(toLinear(max(colour * low, 0.0)) * f.retail.x, 1.0);
}
