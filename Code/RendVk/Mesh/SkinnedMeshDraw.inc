// rend-rewrite M3.12, M5.2: the Vulkan SkinnedMesh::draw and the skinned mesh's scene sync. Included
// by Code/BF2/Geom/SkinnedMesh.cpp in place of its D3D9 body; not a translation unit of its own, so
// it uses that file's helpers.
//
// Since M5.2 the draw keeps only what the engine sees of it: the early outs (the renderer's switch,
// the fade), the height probe, the distance to the camera of the view the FOV override picks and the
// lod selection (kept for the engine's readers of the lod; the scene draws lod 0 with its generated
// levels unless the engine set one, decision 10). The GPU scene (GpuScene/GpuScene.h) is handed the
// instance by skinnedMeshSync, which the scene walk calls for every skinned mesh of an object in the
// world, seen or not (Adapter/SceneWalk.h), with its state in the scene's terms
// (Mesh/SkinnedMeshScene.cpp): the sun factor from the light manager's simple shadow map and the
// first-person decision are made there. Retail's per-frame work for drawing is
// gone: no Ra matrices or parameters, no bone palettes (the touch builds the joints itself), no
// light gather or light easing (M6), no shadow matrices, no queue entries and no SkinnedMeshRenderer
// submission. Design: docs/subsystems/renderer/ (M3.12).

// Mesh/SkinnedMeshScene.cpp. Declared here because this file is included inside namespace geom.

// What the draw decided this frame, for the touch.
struct SkinnedMeshFrame
{
    bool firstPerson = false;  // drawn over the world, after it
    bool ownView = false;      // ... with the first-person view's projection (the FOV override)
    float sunFactor = 1.0f;    // the sun's scale from the simple shadow map
    bool underRoof = false;
};

// Hands the instance's current state to the GPU scene, shown, registering it first if it has no
// live scene instance; returns it, or the null handle when it cannot be registered.
::rendvk::gpuscene::InstanceId skinnedMeshHandOver(SkinnedMesh* mesh, const SkinnedMeshFrame& frame,
                                                   const ::rendvk::gpuscene::Cull& cull);

// PE 0x101A7AF0: the draw, for what the engine sees of it: the early outs, the height probe, the
// distance to the camera of the view the FOV override picks, the lod selection (for the engine's
// readers of the lod) and the frame stamp. Its three stack arguments are unused.
void SkinnedMesh::draw(void*, void*, void*)
{
    if (!rendererFlagAt(0x6A3))
        return;
    const float transparency = m_objectParameters.transparency.value;   // +0x510
    if (transparency < 0.0000099999997f)
        return;

    updateHeightOverTerrain();

    void* const base = dx9rend::g_rendererBase;
    void* view;
    if (m_fov == -1.0f)
        view = dx9rend::rendererGetRenderViewDup();
    else
        view = viewSlot<void*>(base, 0xD4);
    const Mat4* const transform = getGeometryTransformation();
    const Mat4* const camera = viewSlot<const Mat4*>(view, 0x64);
    const float dx = camera->m[12] - transform->m[12];
    const float dy = camera->m[13] - transform->m[13];
    const float dz = camera->m[14] - transform->m[14];
    m_distanceToCamera = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
    updateLodSelection();
    m_dword20 = dx9rend::rendererFrameOrdinal();
}

// The scene sync (Adapter/SceneWalk.h): the draw's early outs but the fade (the scene's; the base
// opacity stands in for the faded transparency), the sun factor from the light manager's simple
// shadow map and the first-person decision, made every frame as the D3D9 body makes them, for every
// skinned mesh in the world.
::rendvk::gpuscene::InstanceId skinnedMeshSync(SkinnedMesh* mesh, const ::rendvk::gpuscene::Cull& cull)
{
    if (!rendererFlagAt(0x6A3))
        return ::rendvk::gpuscene::InstanceId();
    if (static_cast<GeometryInstanceData*>(mesh)->m_float28 < 0.0000099999997f)
        return ::rendvk::gpuscene::InstanceId();

    // The sun's factor, as the D3D9 body computes it (hemiFactor): 1 on the expansion pack's path;
    // otherwise the simple shadow map at the transform, faded by the height above the ground
    // outside, and raised to the light manager's power.
    SkinnedMeshFrame f;
    f.underRoof = mesh->m_byte50 != 0;
    if (!viewSlot<unsigned char>(dx9rend::g_rendererBase, 0xAC))
    {
        const Mat4* const transform = mesh->getGeometryTransformation();
        const float x = transform->m[12];
        const float z = transform->m[14];
        const float hemiA = g_LightManager->sampleSimpleShadowMap(x, z);
        const bool below = g_LightManager->sampleSimpleShadowMapIO(x, z) < 0.5f;
        double factor;
        if (mesh->m_byte50)
            factor = below ? hemiA : 1.0f;
        else if (!below)
        {
            const Vec2& range = g_LightManager->getShadowSunHeightOverFade();
            const float height = *reinterpret_cast<const float*>(&mesh->m_dword4C);
            const float u = (height - range.x) / (range.y - range.x);
            const double c = clampFloat(u, 0.0f, 1.0f);
            factor = c + (1.0 - c) * static_cast<double>(hemiA);
        }
        else
            factor = 1.0;
        f.sunFactor = static_cast<float>(
            std::pow(factor, static_cast<double>(g_LightManager->getShadowSunScalePower())));
    }

    // First person: the FOV override, or a mesh of the local player's vehicle in first-person view
    // (the D3D9 body's decision, made every frame).
    f.ownView = mesh->m_fov != -1.0f;
    f.firstPerson = f.ownView;
    if (!f.firstPerson)
    {
        world::IPlayer* const owner = skinnedMeshLightOwner();
        if (owner && owner->hasFirstPersonView())
        {
            world::IPlayerControlObject* const local =
                static_cast<world::IPlayerControlObject*>(staticMeshControlObject(owner->getVehicle()));
            if (local && !local->getNeverDrawAs1p() && !local->isChildSoldierActive())
            {
                world::IPlayerControlObject* const mine =
                    static_cast<world::IPlayerControlObject*>(staticMeshControlObject(mesh->m_ownerObject));
                if (mesh->m_ownerObject && mine && !mine->getNeverDrawAs1p())
                    f.firstPerson = staticMeshRootParent(owner->getVehicle()) == staticMeshRootParent(mesh->m_ownerObject);
            }
        }
    }

    return skinnedMeshHandOver(mesh, f, cull);
}
