// rend-rewrite M2.7, M2.8: the Vulkan StaticMesh::draw and StaticMesh::drawVanilla. Included by
// Code/BF2/Geom/StaticMesh.cpp in place of Geom/StaticMeshDraw.inc; not a translation unit of its own.
//
// The D3D9 bodies with their queue fill replaced: the walk's CPU work (the early outs, the camera
// distance, the lod choice, the lightmap load, the object parameters, the point-light gather, the
// material culling, the statistics and the frame stamp) is the D3D9 file's,
// and each visible material becomes a draw in our queue (Queue/Queue.h) with a material record
// built from the template's material, in place of a RenderQueueEntry with a RaShader. The gate
// tests the template's pool geometry (m_gpuGeometry) instead of its D3D9 vertex buffer. Water and
// road materials (M3), the point-light pass (M4) and the expansion pack's draw are logged once
// and not queued. Of the lighting inputs the retail arms put into each entry, the draw carries the
// instance's own (the lightmap and its atlas offset, the trees' light scale m_float25C); the sun
// and sky colours and the sun direction are the frame's (scene::Lighting), applied in world space
// by the shader, so step 6 (the sun direction in object space) is left out.
// Design: docs/rend-rewrite/ (M2.7, M2.8).

// Mesh/StaticMeshQueue.cpp. Declared here because this file is included inside namespace geom.

// Queues `material` of a StaticMesh drawn with the technique key `key` (the feature bits retail
// looks its RaShader up by): its material record, the template's pool geometry, the world matrix
// at `transform`, the opacity and the camera distance; into the transparent bucket if
// `transparent`. The instance's lighting inputs: its lightmap (null for none; used when the key
// has the lightmap bit), the four words of its lightmap atlas offset, and the trees' light scale.
void staticMeshQueue(StaticMeshMaterial* material, unsigned int key, const float* transform, float opacity,
                     float distance, bool transparent, const dx9rend::EngineTexture* lightmap,
                     const float* lightmapOffset, float lightScale);

// Logs once that a static-mesh path is not drawn yet and which task ports it (scene::skip).
void staticMeshSkip(const char* path, const char* task);

// The steady clock in milliseconds, and the walk time since `start` added to the queue's CPU-time
// item for static meshes (queue::addWalkTime).
double staticMeshWalkClock();
void staticMeshWalkDone(double start);

namespace {

// Times one walk of a static mesh (M2.7's measure).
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
        staticMeshSkip("StaticMesh expansion-pack draw (staticMeshDrawExpansion)", "not planned");
    else
        drawVanilla();
}


// PE 0x100FC7D0. Selects LOD, lighting and material techniques, then queues visible materials.
// Requires initialized template, renderer, lighting and material tables.
// Initial visibility/enable checks skip the frame stamp; later exits retain it.

void StaticMesh::drawVanilla()
{
    const StaticMeshWalkTimer walkTimer;
    dx9rend::Ra::RaObjectParameters& op = objectParameters();

    // 1. the early outs
    if (op.transparency.value < 0.0000099999997f)                         // ds:1021B0E8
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

    // 6. the sun direction in object space: not computed here. The shader lights in world space
    // with the frame's sun direction (scene::Lighting), so the retail per-instance copy has no reader.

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

            // rend-rewrite M2.7: our queue in place of the retail arms' render queue entries.
            if (t->m_isWater && g_Terrain && m_dword26C)
            {
                staticMeshSkip("StaticMesh water arm (queue RSMTWater)", "M3");
            }
            else if (t->m_isRoad)
            {
                staticMeshSkip("StaticMesh road arm (queue RSMTRoad)", "M3");
            }
            else
            {
                // the ordinary arm's technique key, as retail chooses its RaShader
                const unsigned int bits = materialShaderBits(material, false);
                unsigned int key;
                if (!t->m_isVegetation)
                    key = qualityMask & bits;
                else if (material->m_vegetationNonTiled)                       // +0x1EC
                    key = qualityMask & (m_byte355 ? 0xF0000200u : 0xF0000000u);
                else
                    key = qualityMask & ((m_byte355 ? 0x200u : 0u) | ((bits & 4u) ? 0xF9000000u : 0xFA000000u));
                float distanceToCamera;
                std::memcpy(&distanceToCamera, &m_dword288, sizeof(distanceToCamera));
                // The lightmap offset words as staticMeshStoreLightMapOffset stores them.
                float lightmapOffset[4] = {m_float270, m_float274, 0.0f, 0.0f};
                std::memcpy(&lightmapOffset[2], &m_dword278, sizeof(float));
                std::memcpy(&lightmapOffset[3], &m_dword27C, sizeof(float));
                staticMeshQueue(material, key, m_transform->m, op.transparency.value, distanceToCamera,
                                transparent, reinterpret_cast<const dx9rend::EngineTexture*>(m_dword26C),
                                lightmapOffset, m_float25C);

                if (m_byte354)
                    staticMeshSkip("StaticMesh point-light pass", "M4");
            }
        }
    }

    // 8. the frame stamp
    m_dword20 = dx9rend::rendererFrameOrdinal();                              // +0x54
}
