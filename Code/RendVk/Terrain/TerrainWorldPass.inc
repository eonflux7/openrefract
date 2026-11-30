// rend-rewrite M2.9: the Vulkan Terrain::update, Terrain::renderWorldPassBegin and
// Terrain::renderWorldPassEnd. Included by Code/BF2/Geom/TerrainDraw.cpp in place of
// Geom/TerrainWorldPass.inc; not a translation unit of its own.
//
// The D3D9 arms' order and CPU work, with their draws replaced. update runs the culler's step (LOD,
// visibility, crack fixup) as retail does; the water constants it then writes into the Ra table
// are left to the water's port (M3). renderWorldPassBegin then computes what applyFrameConstants
// computes on the CPU - the camera position with its height above the terrain, which the culler's
// next walk also reads, and, when the lighting is dirty, the morph limits - and draws the terrain
// in one pass into the scene (terrainDrawPatches) where retail draws the lightmap into its light
// target (drawMain). The colour passes retail draws in renderWorldPassEnd (drawFinal) are part of
// that one pass; renderWorldPassEnd draws the surrounding patches (terrainDrawRing), in their
// retail place after the world queues. The water (drawWater) is logged once and not drawn (M3).
// No effect, state manager or D3D9 resource takes part; drawMain, drawFinal, drawSurrounding and
// applyFrameConstants stay in TerrainDraw.cpp, reached only by the D3D9 arms.
// Design: docs/rend-rewrite/ (M2.9).

// Terrain/TerrainWalk.cpp. Declared here because this file is included inside namespace geom.

// Draws the culler's visible nodes of `terrain` into the open scene: per patch its nodes' LOD
// ranges, merged where contiguous as QuadPatch::draw merges them, with the patch's textures and the
// terrain's detail textures, scales, tiling and morph constants.
void terrainDrawPatches(Terrain* terrain);
// Draws the visible surrounding patches of `terrain` (SurroundingPatch::isVisible) into the scene.
void terrainDrawRing(Terrain* terrain);
// Draws the native ground (Ground/Ground.h, M4.5) into the open scene, with the terrain's surfaces.
void terrainDrawGround(Terrain* terrain);
// Whether BF2_REND_VK_RETAIL_TERRAIN=1 draws the retail patches and ring in place of the ground,
// for comparison until they leave the build (M4.6).
bool terrainRetailDraw();
// Logs once that a terrain path is not drawn yet and which task ports it (scene::skip).
void terrainSkip(const char* path, const char* task);

namespace {

// applyFrameConstants' CPU half (PE 0x100D95D0): the camera position, w its height above the
// terrain under it plus 1, and that height, which the culler's walk adds to every LOD distance;
// then, when the lighting is dirty, the morph limits per LOD and the LOD cache reset. The effect
// parameters it sets are not set: no effect draws the terrain.
void terrainFrameValues(Terrain& t)
{
    dx9rend::IRenderView* const view = dx9rend::rendererGetRenderViewDup();        // base +0x50
    {
        const float* const camera = view->getViewMatrixPtr()->m + 12;     // +0x64 row 3
        const float* const packed = staticMeshPackVec4(camera, 1.0f);
        t.m_cameraPosition[1] = packed[1];
        t.m_cameraPosition[0] = packed[0];
        t.m_cameraPosition[2] = packed[2];
        t.m_cameraPosition[3] = packed[3];
    }
    if (!t.m_heightmapCluster)
        t.m_heightmapCluster = heightmapClusterByName();
    if (t.m_heightmapCluster)
    {
        const float cameraY = t.m_cameraPosition[1];
        const Vec3* const p = terrainOriginScratch(*reinterpret_cast<const Vec3*>(t.m_cameraPosition));
        const double h = t.m_heightmapCluster->getHeightInWorldCoords(*p);   // vslot +0x68
        const double d = fabs(static_cast<double>(cameraY) - h);
        t.m_cameraHeightAboveTerrain = static_cast<float>(d);
        t.m_cameraPosition[3] = static_cast<float>(d + 1.0);
    }

    if (!t.m_lightingDirty)
        return;
    t.m_lightingDirty = 0;
    {
        const TerrainCuller* const culler = t.m_culler;
        const double lod = static_cast<double>(culler->lodDistance);
        const float near0 = static_cast<float>(lod * culler->lodFactor20);
        const float far0  = static_cast<float>(lod * culler->lodFactor24);
        const float near1 = static_cast<float>(lod * culler->lodFactor28);
        const double far1 = lod * culler->lodFactor2C;
        const double inv0 = 1.0 / (far0 - near0);
        if (kSquaredMorphLimits)
        {
            const double a = inv0;
            const double b = near0 * inv0;
            t.m_morphLimits[0] = static_cast<float>(a * a);
            t.m_morphLimits[1] = static_cast<float>(b * b);
            const double inv1 = 1.0 / (far1 - near1);
            const double c = near1 * inv1;
            t.m_morphLimits[2] = static_cast<float>(inv1 * inv1);
            t.m_morphLimits[3] = static_cast<float>(c * c);
            t.m_morphLimits[4] = 0.0f;
            t.m_morphLimits[5] = 0.0f;
        }
        else
        {
            t.m_morphLimits[0] = static_cast<float>(inv0);
            t.m_morphLimits[1] = static_cast<float>(inv0 * near0);
            const double inv1 = 1.0 / (far1 - near1);
            t.m_morphLimits[2] = static_cast<float>(inv1);
            t.m_morphLimits[3] = static_cast<float>(inv1 * near1);
            t.m_morphLimits[4] = -1.0f;
            t.m_morphLimits[5] = -1.0f;
        }
    }
    t.m_currentLod = -1;
}

} // anonymous namespace

// the culler's per-frame step; the water constants are the water's (M3).
void Terrain::update()
{
    m_culler->update();
    terrainSkip("Terrain::updateWaterConstants", "M3");
}

// the first arm: update, the frame values, the terrain in one pass (since M4.5 the native ground,
// ring included), the water (skipped).
void Terrain::renderWorldPassBegin()
{
    update();                                                             // vslot +0x28
    terrainFrameValues(*this);
    if (m_drawMain)
    {
        if (terrainRetailDraw())
            terrainDrawPatches(this);
        else
            terrainDrawGround(this);
    }
    if (m_flag35A)
        terrainSkip("Terrain::drawWater", "M3");
}

// the closing arm: the colour passes are in the first arm's pass; the ring, which the ground draws
// with the rest since M4.5, only for the retail comparison.
void Terrain::renderWorldPassEnd()
{
    if (m_flag359 && m_surroundingBuilt && terrainRetailDraw())
        terrainDrawRing(this);
}
