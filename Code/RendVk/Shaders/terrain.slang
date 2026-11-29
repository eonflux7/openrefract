// rend-rewrite M2.9, M3.10: the terrain (Terrain/Terrain.cpp). One pass for the patches, the
// surrounding patches out to the horizon in a pass of their own after the world queues.
//
// The geometry is retail's, part of the retail layer until M4 replaces it (README, Rules):
// - position: the patch grid's column and row times the primary scale plus the patch origin, the
//   height times its y scale, less the geomorph (geoMorphPosition: the LOD's morph delta blended in
//   by the camera distance, plus the border code's delta always);
// - the ring: its grid placed by the ring patch's rows, its heights times the secondary y scale.
// Since M3.10 the surface is the native terrain surface (Shaders/terrainsurface.slang), evaluated
// for the draw's tile (a patch or a ring patch) with the material instance the import made
// (Import/Terrain.cpp), and lit by the frame's light. A patch's lightmap gives the baked inputs as
// the mesh imports read theirs: green the sun's visibility (the shadow input), blue the sky's
// visibility (occlusion). The ring has no lightmap.
// Not drawn: point lights and dynamic shadows (M6), fog (M6), the underwater tint and layer (M5).
//
// The records live in one transient buffer, at the offsets the push constants give; their layouts
// must match Terrain.cpp.
import bindless;
import frame;
import material;
import terrainsurface;
import lighting;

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

// Terrain.cpp, GlobalsRecord.
struct Globals
{
    float4 scale;           // primary x, y, z; patch size
    float4 secondaryScale;  // x, y, z
    float4 camera;          // x, y, z; height above the terrain plus 1
    float4 morphLimits[3];  // per LOD: xy
    float4 morphSelector[3];
    float4 morphAdder[9];   // [LOD * 3 + border code]
    // x: the material buffer, y: the patches' instance, z: the ring's instance (row addresses);
    // w: the ring's texture coordinates and normals are halves
    uint4 header;
};

// Terrain.cpp, PatchRecord.
struct PatchRecord
{
    uint4 vertices;  // buffer, offset, stride
    float4 origin;   // x, z
    TerrainTile tile;
    uint4 baked;     // x: the lightmap
};

// Terrain.cpp, RingRecord.
struct RingRecord
{
    uint4 vertices;  // buffer, heights' offset, normals' offset, normal stride
    uint4 grid;      // buffer, offset, stride
    float4 rowX;     // world x = dot(float3(x, z, 1), rowX.xyz)
    float4 rowZ;
    TerrainTile tile;
};

Globals loadGlobals()
{
    return g_buffers[push.tableBuffer].Load<Globals>(push.globalsOffset);
}

PatchRecord loadPatch()
{
    return g_buffers[push.tableBuffer].Load<PatchRecord>(push.recordsOffset + push.index * 80);
}

RingRecord loadRing()
{
    return g_buffers[push.tableBuffer].Load<RingRecord>(push.recordsOffset + push.index * 96);
}

// The four bytes of a D3DCOLOR element as D3D9 reads them: x is the third byte, y the second, z the
// first, w the fourth.
uint3 colourBytes(uint u)
{
    return uint3((u >> 16) & 0xFF, (u >> 8) & 0xFF, u & 0xFF);
}

float3 unitOr(float3 v, float3 fallback)
{
    return dot(v, v) > 0.0 ? normalize(v) : fallback;
}

// The pixel's colour: the terrain surface of `tile` at the point, lit, with the baked shadow and
// occlusion.
float4 shadeTerrain(FrameConstants f, uint materialBuffer, uint address, TerrainTile tile, float3 world, float3 normal,
                    float2 tileUv, float shadow, float occlusion)
{
    TerrainPoint p;
    p.position = world;
    p.normal = unitOr(normal, float3(0.0, 1.0, 0.0));
    p.tileUv = tileUv;
    p.viewDistance = length(world - f.cameraPosition.xyz);
    SurfaceInputs s = evaluateTerrain(materialBuffer, address, tile, p);
    s.occlusion *= occlusion;
    LightInputs li;
    li.shadow = shadow;
    li.irradiance = float3(0.0, 0.0, 0.0);
    return float4(shade(f.light, s, world, f.cameraPosition.xyz, li), 1.0);
}

struct PatchOut
{
    float4 position : SV_Position;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float2 grid : GRID;  // column and row over the patch size: 0 to 1 across the patch
};

[shader("vertex")]
PatchOut vsPatch(uint vertex : SV_VulkanVertexID)
{
    const Globals g = loadGlobals();
    const PatchRecord p = loadPatch();
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const ByteAddressBuffer vb = g_buffers[p.vertices.x];
    const uint base = p.vertices.y + vertex * p.vertices.z;

    // The single-stream vertex: the grid colour, height, morph deltas, normal colour.
    const uint grid = vb.Load(base);
    const float height = asfloat(vb.Load(base + 4));
    const float3 delta = asfloat(vb.Load3(base + 8));
    const uint normalWord = vb.Load(base + 20);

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

    PatchOut o;
    o.position = worldToClip(f, world);
    o.world = world;
    o.normal = float3(colourBytes(normalWord)) / 255.0 * 2.0 - 1.0;
    o.grid = float2(cell.xy) / g.scale.w;
    return o;
}

// A patch map's coordinate that puts the patch's edges on the map's outer texel centres.
float2 texelCentred(uint texture, float2 uv)
{
    uint w, h;
    g_textures2D[texture].GetDimensions(w, h);
    const float2 size = max(float2(w, h), 1.0);
    return uv * ((size - 1.0) / size) + 0.5 / size;
}

[shader("fragment")]
float4 psPatch(PatchOut i) : SV_Target0
{
    const Globals g = loadGlobals();
    const PatchRecord p = loadPatch();
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    float shadow = 1.0;
    float occlusion = 1.0;
    if (p.baked.x != 0)
    {
        const float4 lightmap = g_textures2D[p.baked.x].Sample(g_samplers[f.light.params.x], texelCentred(p.baked.x, i.grid));
        shadow = lightmap.g;
        occlusion = lightmap.b;
    }
    return shadeTerrain(f, g.header.x, g.header.y, p.tile, i.world, i.normal, i.grid, shadow, occlusion);
}

struct RingOut
{
    float4 position : SV_Position;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float2 uv : UV;  // the ring grid's texture coordinate: 0 to 1 across the ring patch
};

[shader("vertex")]
RingOut vsRing(uint vertex : SV_VulkanVertexID)
{
    const Globals g = loadGlobals();
    const RingRecord r = loadRing();
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const bool halves = g.header.w != 0;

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

    RingOut o;
    o.position = worldToClip(f, world);
    o.world = world;
    o.normal = normal;
    o.uv = uv;
    return o;
}

[shader("fragment")]
float4 psRing(RingOut i) : SV_Target0
{
    const Globals g = loadGlobals();
    const RingRecord r = loadRing();
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    return shadeTerrain(f, g.header.x, g.header.z, r.tile, i.world, i.normal, i.uv, 1.0, 1.0);
}
