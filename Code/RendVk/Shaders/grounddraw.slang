// rend-rewrite M4.5, M5.2 (the air hook), M5.7 (the overlay), M5.8 (the decals): the ground drawn from a view's node list (Ground/Ground.cpp, draw), and the
// check that reads its vertices back (BF2_REND_VK_GROUND_CHECK).
//
// One shared grid mesh: the index buffer names vertices column + row * (kGridSquares + 1), and
// there is no vertex buffer. Each item of the list is an instance; placeGroundVertex (ground.slang)
// puts its vertices on the ground. The pixel shades the terrain surface of the item's region with
// the region's normals, filtered with the mip the pixel's footprint chooses, with the ground overlay
// blended into its inputs before lighting (overlay.slang, M5.7). Native (README, Rules).
import bindless;
import frame;
import ground;
import heightfield;
import material;
import terrainsurface;
import lighting;
import overlay;
import decal;

// The bindless table's buffer binding (bindless.slang), declared writable for the check's output.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Ground.cpp, DrawPush.
struct DrawPush
{
    uint frameBuffer;    // the frame constants (frame.slang, loadFrame)
    uint frameOffset;
    uint viewBuffer;     // the view's GroundView, from byte viewOffset
    uint viewOffset;
    uint nodes;          // the node table
    uint list;           // the view's node list
    uint table;          // the heightfield's region table
    uint surfaces;       // the regions' terrain blocks, a uniform-buffer index (GroundSurfaces)
    uint surfacesOffset; // unused
    uint normalSampler;  // linear, clamped, with mips
    float zoom;          // the view's magnification: the layers' fade takes the distance over it
    uint capacity;       // items of each kind the list holds
    uint checkOut;       // the check: its output buffer
    uint checkItems;     // the check: items of each kind it reads back
    uint overlayBuffer;  // the view's OverlayView (Overlay/Blocks.h) from byte overlayOffset; 0: none
    uint overlayOffset;
};

[[vk::push_constant]] ConstantBuffer<DrawPush> push;

// Ground.cpp, kSurfaceRegions: the regions' terrain blocks, copied for the frame (M6.11).
static const uint kSurfaceRegions = 16;
struct GroundSurfaces
{
    TerrainBlock regions[kSurfaceRegions];
};

// The bindless table's uniform-buffer binding (frame.slang), with the ground's surfaces in it.
[[vk::binding(8, 0)]] ConstantBuffer<GroundSurfaces, ScalarDataLayout> g_groundSurfaces[];

// A region's block in the frame's copy.
struct GroundTerrainBlock : ITerrainBlock
{
    uint surfaces;
    uint region;

    TerrainSurface surface()
    {
        return g_groundSurfaces[surfaces].regions[region].surface;
    }

    TerrainLayer layer(uint i)
    {
        return g_groundSurfaces[surfaces].regions[region].layers[i];
    }
};

struct VsOut
{
    float4 position : SV_Position;
    float3 world : WORLD;
    nointerpolation uint region : REGION;
};

[shader("vertex")]
VsOut vsGround(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    const DrawPush p = push;
    const GroundView v = loadGroundView(p.viewBuffer, p.viewOffset);
    const FrameConstants f = loadFrame(p.frameBuffer, p.frameOffset);
    const GroundVertex g = placeGroundVertex(v, p.nodes, p.table, loadGroundItem(p.list, instance), vertex);
    VsOut o;
    o.position = worldToClip(f, g.world);
    o.world = g.world;
    o.region = g.region;
    return o;
}

// The lit colour, the local lights included. Every node draws with it: since M6.11 a variant without
// the light walk took more registers than this one and drew slower (Ground.cpp, draw).
[shader("fragment")]
SceneOut psGround(VsOut i)
{
    const DrawPush p = push;
    const FrameConstants f = loadFrame(p.frameBuffer, p.frameOffset);
    const HeightRegion r = loadHeightRegion(p.table, i.region);
    const float2 dx = ddx(i.world.xz), dy = ddy(i.world.xz);

    TerrainPoint t;
    t.position = i.world;
    t.normal = regionNormalGrad(r, i.world.xz, dx, dy, p.normalSampler);
    t.viewDistance = length(i.world - f.cameraPosition.xyz) / max(p.zoom, 1e-3);
    GroundTerrainBlock block = { p.surfaces, min(i.region, kSurfaceRegions - 1) };
    float shadow;
    float3 bakedLight;
    SurfaceInputs s = evaluateTerrain(block, t, shadow, bakedLight);
    if (p.overlayBuffer != 0)
        applyOverlay(sampleOverlay(loadOverlayView(p.overlayBuffer, p.overlayOffset), i.world.xz, dx, dy), t.normal, s);
    // The world decals over the overlay (M5.8).
    applyDecals(f, i.world, kDecalGround, true, s);
    LightInputs li;
    li.shadow = sunVisibility(f, i.world, t.normal, i.position.xy, shadow);
    // The baked point light gives way to the local lights near the camera (M6.7).
    li.irradiance = bakedLight * bakedLightShare(f, i.world);
    float3 colour = shade(f.light, s, i.world, f.cameraPosition.xyz, li);
    colour += localLights(f, s, i.world, i.position.xy);
    // The ground does not move: its motion is the camera's (M6.4).
    return sceneOut(air(f, i.world, float4(colour, 1.0)), sceneMotion(f, i.position, worldToPreviousClip(f, i.world)));
}

// The check: every vertex of the first checkItems items of each list (Ground/Blocks.h, kGroundLists:
// `kind` below), placed as vsGround places them, written as four floats (world x, y, z, and the
// morph, negated less 1 where the edge rule placed the vertex) at ((kind * checkItems + item) *
// (kGridSquares + 1)^2 + vertex) * 16. One dispatch row per list.
[shader("compute")]
[numthreads(64, 1, 1)]
void csCheckDraw(uint3 id : SV_DispatchThreadID)
{
    const DrawPush p = push;
    const GroundView v = loadGroundView(p.viewBuffer, p.viewOffset);
    const uint vertices = (v.counts.w + 1) * (v.counts.w + 1);
    const uint kind = id.y;
    const uint item = id.x / vertices;
    const uint vertex = id.x % vertices;
    if (item >= min(groundListCount(p.list, kind, p.capacity), p.checkItems))
        return;
    const GroundVertex g = placeGroundVertex(v, p.nodes, p.table, loadGroundItem(p.list, kind * p.capacity + item), vertex);
    const float w = g.snapped ? -1.0 - g.morph : g.morph;
    g_rw[p.checkOut].Store4(((kind * p.checkItems + item) * vertices + vertex) * 16,
                            asuint(float4(g.world, w)));
}
