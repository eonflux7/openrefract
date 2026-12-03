// TerrainDraw.cpp's helpers that other code shares (declared in Terrain.h): the renderer's statistics,
// the light manager's shadow records, the frustum and box test and the sky light accessors. Included by
// TerrainDraw.cpp in place, inside namespace geom; not a translation unit of its own. The Vulkan
// flavour, which replaces TerrainDraw.cpp with its own terrain (Code/RendVk/Adapter/Terrain.cpp),
// includes it too (docs/subsystems/renderer/, M4.6).

unsigned int& terrainRendererStat(unsigned int byteOffset)
{
    // Renderer vslot +0x6C (getRenderStats, retail `return this + 264`), then the counter.
    unsigned char* const stats = static_cast<unsigned char*>(
        static_cast<dx9rend::IRenderer*>(dx9rend::g_rendererBase)->getRenderStats());
    return *reinterpret_cast<unsigned int*>(stats + byteOffset);
}

std::vector<LightShadowRecord>& terrainShadowRecords()
{
    return lightManagerShadowRecords(g_LightManager);                     // +0x79C
}

unsigned int terrainShadowRecordCount()
{
    return static_cast<unsigned int>(terrainShadowRecords().size());
}

bool terrainFrustumIntersectsBox(const Frustum* frustum, const float* minMax)
{
    const float* plane = reinterpret_cast<const float*>(frustum);           // m_planes[0] at +0
    for (unsigned int i = 0; i < 6; ++i, plane += 4)
    {
        float x, y, z;
        switch (frustum->m_planeOutcodes[i])
        {
        case 0:  x = minMax[0]; y = minMax[1]; z = minMax[2]; break;
        case 1:  x = minMax[3]; y = minMax[1]; z = minMax[2]; break;
        case 2:  x = minMax[0]; y = minMax[4]; z = minMax[2]; break;
        case 3:  x = minMax[3]; y = minMax[4]; z = minMax[2]; break;
        case 4:  x = minMax[0]; y = minMax[1]; z = minMax[5]; break;
        case 5:  x = minMax[3]; y = minMax[1]; z = minMax[5]; break;
        case 6:  x = minMax[0]; y = minMax[4]; z = minMax[5]; break;
        case 7:  x = minMax[3]; y = minMax[4]; z = minMax[5]; break;
        default: x = 0.0f; y = 0.0f; z = 0.0f; break;
        }
        if (static_cast<double>(z) * plane[2] + static_cast<double>(x) * plane[0]
            + static_cast<double>(y) * plane[1] + plane[3] > 0.0)
            return false;
    }
    return true;
}

// Typed sky-light direction/color accessors preserve host interface semantics.
const float* terrainSkyLightDirection(world::LightSource* light)
{
    return &light->getDirection().x;                                               // +0x17C
}

const float* terrainSkyLightColor(world::LightSource* light)
{
    return &light->getColor().x;                                                   // +0x198
}
