// StaticMesh::draw and StaticMesh::drawVanilla, the draw half of StaticMesh.cpp. Included by that
// file in place; not a translation unit of its own. The Vulkan flavour includes
// Code/RendVk/Mesh/StaticMeshDraw.inc instead (docs/subsystems/renderer/, M2.7).


// draw - +0x18, 0x100FF510.  The dispatcher.

void StaticMesh::draw(void* renderView, void* occluder, int flag)
{
    (void)renderView;
    (void)occluder;
    (void)flag;
    if (dx9rend::rendererIsExpansionPack())                                   // +0xAC
        staticMeshDrawExpansion(this);
    else
        drawVanilla();
}


// PE 0x100FC7D0. Selects LOD, lighting and material techniques, then queues visible materials.
// Requires initialized template, renderer, lighting and material tables.
// Initial visibility/enable checks skip the frame stamp; later exits retain it.

void StaticMesh::drawVanilla()
{
    dx9rend::Ra::RaObjectParameters& op = objectParameters();

    // 1. the early outs
    if (op.transparency.value < 0.0000099999997f)                         // ds:1021B0E8
        return;
    StaticMeshTemplate* const t = static_cast<StaticMeshTemplate*>(m_template);
    if (!t->m_vertexStream)                                               // template +0x154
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

    // 2. the camera distance
    dx9rend::IRenderView* const mainView = dx9rend::rendererGetRenderView();    // +0x48
    const Mat4* const camera = mainView->getViewMatrixPtr();                    // +0x64
    float distance;
    {
        // sub_1007AFE0: the camera's translation minus the transform's.
        const Vec3 difference = rendmath::subtract(
            *reinterpret_cast<const Vec3*>(&camera->m[12]),
            *reinterpret_cast<const Vec3*>(&m_transform->m[12]));
        const float dx = difference.x;
        const float dy = difference.y;
        const float dz = difference.z;
        distance = static_cast<float>(std::sqrt(static_cast<double>(dz * dz + dy * dy + dx * dx)));
    }
    *reinterpret_cast<float*>(&m_dword288) = distance;
    *reinterpret_cast<float*>(&op.tail220)  = distance;

    // 3. lod selection
    if (!m_byte357)
    {
        const float radius = m_geomRadii.data()[m_dword314];
        const float lodDistance = mainView->getInverseZoom() * distance - radius;   // +0x2C

        int selected = 0;
        int i = static_cast<int>(m_geomLodDistanceCounts.data()[m_dword314]) - 1;
        if (i >= 0)
        {
            const float* const switchDistances = t->m_geoms[m_dword314].lodDistances.data();
            const float scale = rendererFloat(0x8B0) * rendererFloat(0x84C);
            for (;;)
            {
                if (scale * switchDistances[i] < lodDistance)
                {
                    selected = i + 1;
                    break;
                }
                if (--i < 0)
                    break;
            }
        }

        m_dword320 = 0;
        if (rendererByte(0x708))
        {
            for (int bucket = 3; bucket >= 0; --bucket)
            {
                const float threshold = (bucket < 0 || bucket > 3)
                    ? 0.0f
                    : rendererFloat(0x70C + 4u * static_cast<unsigned int>(bucket));
                if (lodDistance > threshold)
                {
                    m_dword320 = static_cast<unsigned int>(bucket + 1);
                    break;
                }
            }
        }

        if (selected != static_cast<int>(m_dword318))
        {
            typedef void (__thiscall* SetLodFn)(void*, int);
            reinterpret_cast<SetLodFn>(m_vptr[0x78 / 4])(this, selected);
            m_byte357 = 0;
        }
    }
    if (smr->m_byte94 && !m_byte357)
    {
        typedef void (__thiscall* SetLodFn)(void*, int);
        reinterpret_cast<SetLodFn>(m_vptr[0x78 / 4])(this, 0);
        m_byte357 = 0;
    }

    // 4. the lightmap, the view, the parameters
    if (!m_dword26C && !m_byte35A)
        loadLightmap();
    prepareView();
    updateObjectParameters();

    const bool transparent = op.transparency.value < 1.0f;

    // 5. the point-light gather
    m_vector2D0.clear();                                                  // sub_100E1C20(0, 0)
    if (!transparent)
    {
        const int maxLights = g_LightManager->getMaxLightsPerStaticMesh();          // +0x68
        const unsigned int required = m_dword26C ? 0x11B09u : 0x1B09u;
        g_LightManager->gatherLightsForGeometry(this, m_vector2D0,
                                                static_cast<unsigned int>(maxLights),
                                                required, 0u, true);                // +0x20
    }

    const unsigned int lightCount = static_cast<unsigned int>(m_vector2D0.size());
    const bool hasLights = lightCount != 0 && !transparent;
    m_byte354 = hasLights ? 1 : 0;

    if (hasLights)
    {
        // The fill record, built on the stack exactly as sub_10046540 builds one: fourteen zero
        // words, then 1.0f at +0x3C and +0x40, +0x38 untouched.
        dx9rend::Ra::RaLightRecord fill;
        std::memset(&fill, 0, 0x38);
        fill.float3C = 1.0f;
        fill.float40 = 1.0f;
        m_vector2E0.resize(lightCount, fill);                            // sub_10102690

        world::LightSource* const* const lights = m_vector2D0.data();
        dx9rend::Ra::RaLightRecord* const records = m_vector2E0.data();
        const float* const m = m_matrix290.m;
        for (unsigned int k = 0; k < lightCount; ++k)
        {
            world::LightSource* const light = lights[k];
            dx9rend::Ra::RaLightRecord& record = records[k];

            const float* const p = &light->getAbsoluteTransformation().m[12];   // PE +0x80
            const float z = ((p[2] * m[10] + m[6] * p[1]) + m[2] * p[0]) + m[14];
            const float y = ((m[1] * p[0] + p[2] * m[9]) + p[1] * m[5]) + m[13];
            const float x = ((m[4] * p[1] + m[0] * p[0]) + p[2] * m[8]) + m[12];
            record.position[0] = x;
            record.position[1] = y;
            record.position[2] = z;

            const float range = light->getAttenuationRange2();                   // PE +0x190
            record.invRangeSq = 1.0f / (range * range);

            const Vec3& color = light->getColor();                               // PE +0x198
            record.color[0] = color.x;
            record.color[1] = color.y;
            record.color[2] = color.z;
        }
    }

    // 6. the sun direction in object space
    float sunDirection[3] = { 0.0f, 0.0f, 0.0f };
    {
        world::LightSource* const sky = g_LightManager->getSkyLight();         // +0x28
        if (sky)
        {
            const Vec3& d = sky->getDirection();                               // PE +0x17C
            const float* const m = m_matrix290.m;
            sunDirection[0] = (m[4] * d.y + m[8] * d.z) + d.x * m[0];
            sunDirection[1] = (m[1] * d.x + m[5] * d.y) + m[9] * d.z;
            sunDirection[2] = (m[2] * d.x + m[6] * d.y) + m[10] * d.z;
        }
    }

    // 7. the materials
    if (!m_byte356)
    {
        unsigned int maskIndex = rendererDword(0x6CC);
        if (rendererByte(0x6D0))
        {
            const unsigned int maskCount = static_cast<unsigned int>(g_staticMeshQualityMasks.size());
            // `count` when the lod is past the end - one element past the vector.  Shipped.
            maskIndex = (maskCount < m_dword318) ? maskCount : m_dword318;
        }
        else if (rendererByte(0x708) && m_dword320 > maskIndex)
        {
            maskIndex = m_dword320;
        }
        const unsigned int qualityMask = g_staticMeshQualityMasks.data()[maskIndex];

        StaticMeshMaterial* const materialsFirst =
            m_dword310->data();
        const unsigned int materialCount = materialsFirst
            ? static_cast<unsigned int>(
                  (m_dword310->data() + m_dword310->size()) - materialsFirst)
            : 0u;

        for (unsigned int i = 0; i < materialCount; ++i)
        {
            m_dword31C = i;
            StaticMeshMaterial* const material =
                m_dword310->data() + i;

            if (smr->m_flags60[0])
            {
                StaticMeshBoundsCorners corners(material->m_bounds, *m_transform);   // +0x198
                const Frustum* const frustum =
                    dx9rend::rendererGetRenderViewDup()->getFrustumPtr();        // +0x50, +0x74
                if (corners.outside(*frustum))
                {
                    ++smr->m_culledMaterials;
                    continue;
                }
            }

            dx9rend::RenderQueueEntry* const entry = dx9rend::renderEntryPoolAcquire();
            entry->materialParameters = material->m_parameters;              // +0x2C
            entry->material           = material;
            entry->objectParameters   = &op;

            dx9rend::Ra::RaLightRecord* const sun =
                static_cast<dx9rend::Ra::RaLightRecord*>(entry->lightArray.lights.value);
            {
                const Vec3& sunColor = g_LightManager->getStaticSunColor();      // +0x1D8
                sun->color[0] = sunColor.x;
                sun->color[1] = sunColor.y;
                sun->color[2] = sunColor.z;
                sun->direction[0] = sunDirection[0];
                sun->direction[1] = sunDirection[1];
                sun->direction[2] = sunDirection[2];
            }

            if (t->m_isWater && g_Terrain && m_dword26C)
            {
                // the water arm
                std::memcpy(op.world.value, m_transform->m, sizeof(op.world.value));
                std::memcpy(op.viewProjection.value,
                            dx9rend::rendererGetRenderViewDup()->getViewProjectionMatrixPtr()->m,
                            sizeof(op.viewProjection.value));
                dx9rend::EngineTexture* const lightmap =
                    reinterpret_cast<dx9rend::EngineTexture*>(m_dword26C);
                if (lightmap)
                {
                    staticMeshSwapD3DTexture(entry->lighting.lightMap.value, lightmap->baseTexture);
                    staticMeshStoreLightMapOffset(entry, this);
                }

                const Terrain* const terrain = static_cast<const Terrain*>(g_Terrain);
                dx9rend::Ra::RaShader* const nearShader = terrain->m_waterDistantTechnique;   // +0x718
                dx9rend::Ra::RaShader* const farShader  = terrain->m_waterDistantTechnique2;  // +0x71C
                const float threshold = terrain->m_waterTechniqueMargin;                      // +0x70C
                MeshBounds* const bounds = &m_dword30C->bounds;
                if (bounds->dirty)
                    meshBoundsFinalize(*bounds);
                float waterDistance;
                std::memcpy(&waterDistance, &m_dword288, sizeof(waterDistance));
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
                // [CHOSEN, not recovered] Retain the FSub intermediate through the comparison.
                const bool farWater = bf2x87::greater(bf2x87::sub(bf2x87::wide(waterDistance),
                    bf2x87::wide(bounds->radius)), bf2x87::wide(threshold));
#else
                const bool farWater = waterDistance - bounds->radius > threshold;
#endif
                // The shipped FCOM branch selects the near shader for unordered values too.
                staticMeshMaterialShader(material) =
                    farWater ? farShader : nearShader;

                // The material block's CubeMap holder (material + 0x148 / +0x14C): the terrain's
                // +0x6C0 object's texture, else the LightManager's cube at its +0x248.
                if (!staticMeshMaterialCubeMap(material))
                {
                    const TerrainEnvMapRecord* const terrainCube =
                        static_cast<const Terrain*>(g_Terrain)->m_waterEnvMap; // +0x6C0, fresh owner
                    dx9rend::EngineTexture* const cube = terrainCube
                        ? static_cast<dx9rend::EngineTexture*>(terrainCube->texture)    // +0x10
                        : lightManagerBlackCubeTexture(g_LightManager);                  // +0x248
                    holderSetTexture(staticMeshMaterialParameters(material).cubeMap, cube);
                }
                entry->shader = staticMeshMaterialShader(material);
                dx9rend::renderQueueAddToSlot(9, entry);                         // RSMTWater, +0x28
            }
            else if (t->m_isRoad)
            {
                // the road arm
                std::memcpy(op.world.value, m_transform->m, sizeof(op.world.value));
                std::memcpy(op.viewProjection.value,
                            dx9rend::rendererGetRenderViewDup()->getViewProjectionMatrixPtr()->m,
                            sizeof(op.viewProjection.value));
                dx9rend::EngineTexture* const scratch =
                    dx9rend::rendererGetHemiScratchTexture();                    // Renderer +0x774
                if (scratch)
                    staticMeshSwapD3DTexture(entry->lighting.lightMap.value, scratch->baseTexture);

                dx9rend::Ra::RaShader* shader;
                // DetailMap.value: material +0xF0, parameter block +0xC4.
                if (staticMeshMaterialParameters(material).detailMap.value == 0)
                    shader = staticMeshFindShaderBits(0xF1000000u);
                else if (t->m_roadNoBlend)
                    shader = staticMeshFindShaderBits(0xF4000000u);
                else
                    shader = staticMeshFindShaderBits(0xF2000000u);
                staticMeshMaterialShader(material) = shader;
                entry->shader = shader;
                dx9rend::renderQueueAddToSlot(8, entry);                         // RSMTRoad, +0x24
            }
            else
            {
                // the ordinary arm
                const unsigned int bits = materialShaderBits(material, false);
                if (!t->m_isVegetation)
                {
                    staticMeshMaterialShader(material) = staticMeshFindShaderBits(qualityMask & bits);
                }
                else if (material->m_vegetationNonTiled)                       // +0x1EC
                {
                    const float f = m_float25C;
                    const Vec3& treeSun = g_LightManager->getTreeSunColor();     // +0x1C8
                    const float sx = f * treeSun.x;
                    const float sy = f * treeSun.y;
                    const float sz = f * treeSun.z;
                    sun->color[2] = sz * f;
                    sun->color[0] = sx * f;
                    sun->color[1] = sy * f;
                    staticMeshMaterialShader(material) = staticMeshFindShaderBits(
                        qualityMask & (m_byte355 ? 0xF0000200u : 0xF0000000u));

                    const Vec3& ambient = g_LightManager->getTreeAmbientColor();  // +0x40
                    const float scaled[3] = { f * ambient.x, f * ambient.y, f * ambient.z };
                    const float* const packed = staticMeshPackVec4(scaled, 1.0f);
                    entry->lighting.overGrowthAmbient.value[0] = packed[0];
                    entry->lighting.overGrowthAmbient.value[1] = packed[1];
                    entry->lighting.overGrowthAmbient.value[2] = packed[2];
                    entry->lighting.overGrowthAmbient.value[3] = packed[3];

                    IBase* const found =
                        classManager->getSingleton(renddx9abi::HostString("WindManager"));
                    world::WindManager* const wind =
                        static_cast<world::WindManager*>(static_cast<void*>(found));
                    op.windSpeed.value = wind->getWindSpeed(
                        *reinterpret_cast<const Vec3*>(&m_transform->m[12]));     // +0x30
                    std::memcpy(op.world.value, m_transform->m, sizeof(op.world.value));
                }
                else
                {
                    unsigned int key = m_byte355 ? 0x200u : 0u;
                    key |= (bits & 4u) ? 0xF9000000u : 0xFA000000u;
                    staticMeshMaterialShader(material) = staticMeshFindShaderBits(qualityMask & key);

                    const float f2 = m_float25C * m_float25C;
                    sun->color[0] *= f2;
                    sun->color[1] *= f2;
                    sun->color[2] *= f2;
                    sun->scaled24 *= f2;

                    const Vec3& skyColor = g_LightManager->getStaticSkyColor();   // +0x1E8
                    const float f = m_float25C;
                    const float scaled[3] = { f * skyColor.x, f * skyColor.y, f * skyColor.z };
                    const float* const packed = staticMeshPackVec4(scaled, 1.0f);
                    entry->lighting.overGrowthAmbient.value[0] = packed[0];
                    entry->lighting.overGrowthAmbient.value[1] = packed[1];
                    entry->lighting.overGrowthAmbient.value[2] = packed[2];
                    entry->lighting.overGrowthAmbient.value[3] = packed[3];
                }

                dx9rend::EngineTexture* const lightmap =
                    reinterpret_cast<dx9rend::EngineTexture*>(m_dword26C);
                if (lightmap && (bits & 1u) != 0)
                {
                    staticMeshSwapD3DTexture(entry->lighting.lightMap.value, lightmap->baseTexture);
                    staticMeshStoreLightMapOffset(entry, this);
                }

                entry->shader = staticMeshMaterialShader(material);
                dx9rend::renderQueueEnqueue(entry, transparent, false, false);

                if (m_byte354)
                {
                    // the point-light pass: one entry per gathered light
                    dx9rend::Ra::RaShader* pointShader;
                    if (material->m_vegetationNonTiled)                        // +0x1EC
                    {
                        pointShader = staticMeshFindShaderBits(
                            m_byte355 ? 0xF0000600u : 0xF0000400u);
                    }
                    else
                    {
                        const ShaderMaterial* const shaderMaterial = material->m_shaderMaterial;
                        unsigned int pointBits = g_shaderComboFlags[shaderMaterial->shaderCombo];
                        typedef unsigned int (__thiscall* GetFlagsFn)(const void*);
                        if ((reinterpret_cast<GetFlagsFn>(m_vptr[0xC4 / 4])(this)
                             & 1u) != 0)
                            pointBits &= ~8u;
                        pointBits |= 0x400u;
                        if (material->m_alphaMode == 2u)                       // +0x17C
                            pointBits |= 0x800u;
                        pointShader = staticMeshFindShaderBits(qualityMask & pointBits);
                    }
                    staticMeshMaterialShader(material) = pointShader;

                    for (unsigned int k = 0; ; ++k)
                    {
                        const unsigned int recordCount =
                            static_cast<unsigned int>(m_vector2E0.size());
                        if (k >= recordCount)
                            break;

                        dx9rend::RenderQueueEntry* const lightEntry =
                            dx9rend::renderEntryPoolAcquire();
                        dx9rend::Ra::RaLightRecord* const destination =
                            static_cast<dx9rend::Ra::RaLightRecord*>(
                                lightEntry->lightArray.lights.value);
                        lightEntry->material           = material;
                        lightEntry->materialParameters = material->m_parameters;
                        lightEntry->objectParameters   = &op;
                        lightEntry->shader             = staticMeshMaterialShader(material);
                        *destination = m_vector2E0[k];
                        dx9rend::renderQueueEnqueue(lightEntry, transparent, false, true);
                    }
                }
            }
        }
    }

    // 8. the frame stamp
    m_dword20 = dx9rend::rendererFrameOrdinal();                              // +0x54
}
