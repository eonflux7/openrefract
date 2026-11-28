// rend-rewrite M2.7, M2.8, M3.5, M3.6: the Vulkan StaticMesh::draw. Included by
// Code/BF2/Geom/StaticMesh.cpp in place of Geom/StaticMeshDraw.inc; not a translation unit of its
// own.
//
// Since M3.6 the draw is a touch: the instance joins the frame's live list of the GPU scene
// (GpuScene/GpuScene.h), and what changed since it was last touched (its transform, variant,
// opacity and lightmap) is handed over in the scene's terms (Mesh/StaticMeshScene.cpp). The early
// outs that decide whether retail draws the instance at all stay: the fade, the renderer's switches
// for static meshes, roads and overgrowth, and the material override flag. So does the lazy
// lightmap load and the frame stamp. Retail's per-frame work is gone: no LOD choice (the scene
// draws lod 0 or the lod the engine set explicitly; generated levels of detail are M3.8), no object
// parameters, no point-light gather (M6), no per-material frustum test (M3.9) and no statistics.
// Water and road materials (M5) and the expansion pack's draw are logged once and not drawn.
// Design: docs/rend-rewrite/ (M2.7, M3.5, M3.6).

// Mesh/StaticMeshScene.cpp. Declared here because this file is included inside namespace geom.

// Hands the instance's current state to the GPU scene and touches it; registers it there first if
// it has no live scene instance.
void staticMeshTouch(StaticMesh* mesh);

// Logs once that a static-mesh path is not drawn yet and which task ports it (scene::skip).
void staticMeshSkip(const char* path, const char* task);

// The steady clock in milliseconds, and the time since `start` added to the frame's
// "cpu:static mesh touch" timing item.
double staticMeshWalkClock();
void staticMeshWalkDone(double start);

namespace {

struct StaticMeshWalkTimer
{
    const double start = staticMeshWalkClock();
    ~StaticMeshWalkTimer() { staticMeshWalkDone(start); }
};

} // namespace


// draw - +0x18, 0x100FF510.  The dispatcher.

void StaticMesh::draw(void* renderView, void* occluder, int flag)
{
    (void)renderView;
    (void)occluder;
    (void)flag;
    if (dx9rend::rendererIsExpansionPack())                                   // +0xAC
    {
        staticMeshSkip("StaticMesh expansion-pack draw (staticMeshDrawExpansion)", "not planned");
        return;
    }

    // The early outs of drawVanilla (PE 0x100FC7D0); the first three skip the frame stamp.
    const StaticMeshWalkTimer walkTimer;
    if (objectParameters().transparency.value < 0.0000099999997f)        // ds:1021B0E8
        return;
    StaticMeshTemplate* const t = static_cast<StaticMeshTemplate*>(m_template);
    if (!t->m_gpuGeometry.indices)                                        // rend-rewrite: pool geometry
        return;
    StaticMeshRenderer* const smr = staticMeshRenderer();
    if (!smr->m_enabled && !t->m_isRoad)
        return;
    if (t->m_isRoad && !rendererByte(0x6A4))
        return;
    if (!rendererByte(0x6A7))
    {
        world::IObject* const owner = static_cast<world::IObject*>(m_dword330);
        if (owner && owner->getIsOvergrowth())                            // IObject PE +0x12C
            return;
    }

    if (!m_dword26C && !m_byte35A)
        loadLightmap();

    if (!m_byte356 && m_transform)
    {
        if (t->m_isWater && g_Terrain && m_dword26C)
            staticMeshSkip("StaticMesh water arm (queue RSMTWater)", "M5");
        else if (t->m_isRoad)
            staticMeshSkip("StaticMesh road arm (queue RSMTRoad)", "M5");
        else
            staticMeshTouch(this);
    }

    m_dword20 = dx9rend::rendererFrameOrdinal();                              // +0x54
}
