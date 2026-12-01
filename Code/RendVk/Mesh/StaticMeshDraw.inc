// rend-rewrite M2.7, M2.8, M3.5, M3.6, M5.2: the Vulkan StaticMesh::draw and the static mesh's
// scene sync. Included by Code/BF2/Geom/StaticMesh.cpp in place of Geom/StaticMeshDraw.inc; not a
// translation unit of its own.
//
// Since M5.2 the draw keeps only what the engine sees of retail's: its early outs, the lazy
// lightmap load and the frame stamp. The GPU scene (GpuScene/GpuScene.h) is handed the instance by
// staticMeshSync, which the scene walk calls for every static mesh of an object in the world, seen
// or not (Adapter/SceneWalk.h): the same switches decide whether it is shown, and what changed (its
// transform, variant, base opacity, lightmap and cull) is handed over in the scene's terms
// (Mesh/StaticMeshScene.cpp). The distance fade is the scene's (gpuscene::Cull), so the base opacity
// replaces the engine's faded transparency. Retail's per-frame work is gone: no LOD choice (the scene
// draws lod 0 with its generated levels, or the lod the engine set explicitly; M3.8), no object
// parameters, no point-light gather (M6), no per-material frustum test (M3.9) and no statistics.
// Water templates' instances are handed over as any static mesh (M5.11): their materials are water
// surfaces, drawn by the water pass. The expansion pack's draw is logged once and not drawn; flat road
// templates draw into the ground overlay (M5.7, Import/StaticMesh.h, staticRoadSync), solid ones as
// any static mesh.
// Design: docs/rend-rewrite/ (M2.7, M3.5, M3.6, M5.2).

// Mesh/StaticMeshScene.cpp. Declared here because this file is included inside namespace geom.

// Hands the instance's current state to the GPU scene, shown, registering it first if it has no
// live scene instance; returns it, or the null handle when it cannot be registered.
::rendvk::gpuscene::InstanceId staticMeshHandOver(StaticMesh* mesh, const ::rendvk::gpuscene::Cull& cull);

// Logs once that a static-mesh path is not drawn yet and which task ports it (scene::skip).
void staticMeshSkip(const char* path, const char* task);

// Whether retail's switches let the instance draw at all: the early outs of drawVanilla (PE
// 0x100FC7D0) but the fade, which is the scene's.
bool staticMeshSwitchesAllow(StaticMesh* mesh)
{
    StaticMeshTemplate* const t = static_cast<StaticMeshTemplate*>(mesh->m_template);
    if (!t->m_gpuGeometry.indices)                                        // rend-rewrite: pool geometry
        return false;
    StaticMeshRenderer* const smr = staticMeshRenderer();
    if (!smr->m_enabled && !t->m_isRoad)
        return false;
    if (t->m_isRoad && !rendererByte(0x6A4))
        return false;
    if (!rendererByte(0x6A7))
    {
        world::IObject* const owner = static_cast<world::IObject*>(mesh->m_dword330);
        if (owner && owner->getIsOvergrowth())                            // IObject PE +0x12C
            return false;
    }
    return true;
}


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
    if (objectParameters().transparency.value < 0.0000099999997f)        // ds:1021B0E8
        return;
    if (!staticMeshSwitchesAllow(this))
        return;
    if (!m_dword26C && !m_byte35A)
        loadLightmap();
    m_dword20 = dx9rend::rendererFrameOrdinal();                              // +0x54
}

::rendvk::gpuscene::InstanceId staticMeshSync(StaticMesh* mesh, const ::rendvk::gpuscene::Cull& cull)
{
    if (dx9rend::rendererIsExpansionPack())
        return ::rendvk::gpuscene::InstanceId();
    if (static_cast<GeometryInstanceData*>(mesh)->m_float28 < 0.0000099999997f)
        return ::rendvk::gpuscene::InstanceId();
    if (!staticMeshSwitchesAllow(mesh))
        return ::rendvk::gpuscene::InstanceId();
    if (!mesh->m_dword26C && !mesh->m_byte35A)
        mesh->loadLightmap();
    if (mesh->m_byte356 || !mesh->m_transform)
        return ::rendvk::gpuscene::InstanceId();
    StaticMeshTemplate* const t = static_cast<StaticMeshTemplate*>(mesh->m_template);
    if (t->m_isWater)
    {
        // A water surface (M5.11): an instance like any static mesh, whose parts the water pass draws
        // (Import/Water.h), with its height published. Retail's water arm (with a lightmap and a
        // terrain) and its plain arm become the same surface.
        const ::rendvk::gpuscene::InstanceId id = staticMeshHandOver(mesh, cull);
        if (id)
            ::rendvk::retail::staticWaterBody(mesh->m_scene, mesh->m_transform->m);
        return id;
    }
    if (t->m_isRoad && t->m_import.roadMesh)
    {
        // A flat road draws into the ground overlay (M5.7), not as a scene instance; a solid one (a
        // concrete slab) is handed over as any static mesh.
        ::rendvk::retail::staticRoadSync(*t, mesh->m_scene, mesh->m_transform->m);
        return ::rendvk::gpuscene::InstanceId();
    }
    return staticMeshHandOver(mesh, cull);
}
