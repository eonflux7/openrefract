// rend-rewrite M3.11, M5.2: the Vulkan BundledMesh::draw and the bundled mesh's scene sync. Included
// by Code/BF2/Geom/BundledMeshDraw.cpp in place of its D3D9 body; not a translation unit of its own,
// so it uses that file's helpers.
//
// Since M5.2 the draw keeps only what the engine sees of it, and the GPU scene
// (GpuScene/GpuScene.h) is handed the instance by bundledMeshSync, which the scene walk calls for
// every bundled mesh of an object in the world, seen or not (Adapter/SceneWalk.h), with its state in
// the scene's terms (Mesh/BundledMeshScene.cpp). What decides whether and how retail draws it stays,
// in retail's order: the early outs (the state manager's switch, the template's load, the part
// transforms, the base opacity), the zero-matrix marker, the sun factor from the light manager's
// simple shadow map and the first-person decision. Retail's per-frame work for drawing is gone: no LOD choice (the
// scene draws lod 0 with its generated levels, or the lod the engine set; decision 10), no light
// gather or shadow fade (M6), no Ra parameters or queue entries, no cockpit static sun, and no
// additive glows here (glare sprites from the scene hand-over since M6.9). Design: docs/subsystems/renderer/ (M3.11).

// Mesh/BundledMeshScene.cpp. Declared here because this file is included inside namespace geom.

// What the draw decided this frame, for the touch.
struct BundledMeshFrame
{
    bool firstPerson = false;  // drawn over the world, after it
    bool ownView = false;      // ... with the first-person view's projection (the FOV override)
    float sunFactor = 1.0f;    // the sun's scale from the simple shadow map
    bool underRoof = false;
};

// Hands the instance's current state to the GPU scene, shown, registering it first if it has no
// live scene instance; returns it, or the null handle when it cannot be registered.
::rendvk::gpuscene::InstanceId bundledMeshHandOver(BundledMesh* mesh, const BundledMeshFrame& frame,
                                                   const ::rendvk::gpuscene::Cull& cull);

// PE 0x10104F70: the draw, for what the engine sees of it: the early outs, the height probe every
// other frame, the distance to the camera, the zero-matrix marker and the frame stamp. Its three
// stack arguments are unused (`retn 0xC`).
void BundledMesh::draw(void*, void*, void*)
{
    if (!g_bundledMeshStateManager->getEnabled())
        return;
    if (!m_template->m_loaded)
        return;
    if (!m_partTransforms)
        return;
    if (m_parameters.transparency.value < 1.0e-5f)
        return;
    const unsigned int frame = frameOrdinal();
    if (frame - m_heightFrame >= 2)
    {
        m_heightFrame = frame;
        updateHeightOverTerrain();
    }
    void* const view = slot<void*>(dx9rend::g_rendererBase, 0x48);
    const Mat4* const transform = getGeometryTransformation();
    const Mat4& camera = slot<const Mat4&>(view, 0x64);
    const Vec3 difference = rendmath::subtract(position(camera), position(*transform));
    m_distanceToCamera = static_cast<float>(
        std::sqrt(difference.z * difference.z + difference.y * difference.y + difference.x * difference.x));
    if (m_template->m_maxPartCount > 1 && m_partTransforms[1] == &bundledMeshZeroMatrix())
        for (unsigned int i = 1; i < m_template->m_maxPartCount; ++i)
            m_partTransforms[i] = m_partTransforms[0];
    m_drawFrame = frameOrdinal();
}

// The scene sync (Adapter/SceneWalk.h): the draw's early outs but the fade (the scene's; the base
// opacity stands in for the faded transparency), the zero-matrix marker (part 1 holding it points
// every part at part 0, as the D3D9 body does to the instance's pointers), the sun factor from the
// light manager's simple shadow map and the first-person decision, made every frame as the D3D9
// body makes them, for every bundled mesh in the world.
::rendvk::gpuscene::InstanceId bundledMeshSync(BundledMesh* mesh, const ::rendvk::gpuscene::Cull& cull)
{
    if (!g_bundledMeshStateManager->getEnabled() || !mesh->m_template->m_loaded || !mesh->m_partTransforms)
        return ::rendvk::gpuscene::InstanceId();
    if (static_cast<GeometryInstanceData*>(mesh)->m_float28 < 1.0e-5f)
        return ::rendvk::gpuscene::InstanceId();
    if (mesh->m_template->m_maxPartCount > 1 && mesh->m_partTransforms[1] == &bundledMeshZeroMatrix())
        for (unsigned int i = 1; i < mesh->m_template->m_maxPartCount; ++i)
            mesh->m_partTransforms[i] = mesh->m_partTransforms[0];

    // The sun's factor, as the D3D9 body computes it for its sun colour (hemiFactor): on the
    // expansion pack's path 1; otherwise the simple shadow map at part 0, faded by the height above
    // the ground outside, and raised to the light manager's power.
    BundledMeshFrame f;
    f.underRoof = mesh->m_underRoof != 0;
    if (!slot<bool>(dx9rend::g_rendererBase, 0xAC))
    {
        const Vec3& p = position(*mesh->m_partTransforms[0]);
        const float sample = g_LightManager->sampleSimpleShadowMap(p.x, p.z);
        const float io = g_LightManager->sampleSimpleShadowMapIO(p.x, p.z);
        float factor = 1.0f;
        if (mesh->m_underRoof)
        {
            if (io < 0.5f)
                factor = sample;
        }
        else if (!(io < 0.5f))
        {
            const Vec2& range = g_LightManager->getShadowSunHeightOverFade();
            float u = (mesh->m_shadowSunHeight - range.x) / (range.y - range.x);
            if (u >= 1.0f)
                u = 1.0f;
            if (!(u >= 0.0f))
                u = 0.0f;
            factor = u + (1.0f - u) * sample;
        }
        f.sunFactor = static_cast<float>(
            std::pow(static_cast<double>(factor), static_cast<double>(g_LightManager->getShadowSunScalePower())));
    }

    // First person: the FOV override, or a mesh of the local player's vehicle in first-person view
    // without the top-down camera (the D3D9 body's decision, made every frame).
    unsigned int fovBits;
    std::memcpy(&fovBits, &mesh->m_fov, 4);
    f.ownView = fovBits != 0xBF800000u;
    f.firstPerson = f.ownView;
    if (!f.firstPerson)
    {
        world::IPlayer* const player = localPlayer();
        if (player && player->hasFirstPersonView())
        {
            world::IPlayerControlObject* const local = controlObject(player->getVehicle());
            if (local && !local->getNeverDrawAs1p() && !local->isChildSoldierActive())
            {
                world::IPlayerControlObject* const mine = controlObject(mesh->m_ownerObject);
                if (mesh->m_ownerObject && mine && !mine->getNeverDrawAs1p())
                {
                    void* const localRoot = staticMeshRootParent(player->getVehicle());
                    f.firstPerson = localRoot == staticMeshRootParent(mesh->m_ownerObject);
                }
                if (player->getOverheadCameraTopDownView())
                    f.firstPerson = false;
            }
        }
    }
    return bundledMeshHandOver(mesh, f, cull);
}
