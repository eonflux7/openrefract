// TerrainAabb, the bounds record the terrain, overgrowth, undergrowth and the light manager share
// (QuadPatch.h). Included by QuadPatch.cpp in place, inside namespace geom; not a translation unit of
// its own. The Vulkan flavour, which replaces QuadPatch.cpp with its own terrain
// (Code/RendVk/Adapter/Terrain.cpp), includes it too (docs/subsystems/renderer/, M4.6).

// TerrainAabb - sub_100E7180 / sub_101C5EB0.

const float* TerrainAabb::corner(float out[3], int index) const
{
    switch (index)
    {
    case 0:  out[1] = min.y; out[0] = min.x; out[2] = min.z; break;
    case 1:  out[1] = min.y; out[0] = min.x; out[2] = max.z; break;
    case 2:  out[1] = max.y; out[0] = min.x; out[2] = min.z; break;
    case 3:  out[1] = max.y; out[0] = min.x; out[2] = max.z; break;
    case 4:  out[1] = min.y; out[0] = max.x; out[2] = min.z; break;
    case 5:  out[1] = min.y; out[0] = max.x; out[2] = max.z; break;
    case 6:  out[1] = max.y; out[0] = max.x; out[2] = min.z; break;
    case 7:  out[1] = max.y; out[0] = max.x; out[2] = max.z; break;
    default: out[1] = 0.0f; out[2] = 0.0f; out[0] = 0.0f; break;
    }
    return out;
}

void TerrainAabb::refresh()
{
    float best = 0.0f;
    for (int i = 0; i < 8; ++i)
    {
        float c[3];
        corner(c, i);
        const double d = static_cast<double>(c[0]) * c[0] + static_cast<double>(c[1]) * c[1]
                       + static_cast<double>(c[2]) * c[2];
        if (d > best)
            best = static_cast<float>(d);
    }
    cornerLength = static_cast<float>(std::sqrt(static_cast<double>(best)));
    best = 0.0f;
    const double sumX = static_cast<double>(max.x) + min.x;
    float sumY = max.y + min.y;
    float sumZ = max.z + min.z;
    sumZ = sumZ * 0.5f;
    centre.z = sumZ;
    centre.x = static_cast<float>(sumX * 0.5);
    centre.y = sumY * 0.5f;
    for (int i = 0; i < 8; ++i)
    {
        float c[3];
        corner(c, i);
        const double dy = static_cast<double>(c[1]) - centre.y;
        const double dz = static_cast<double>(c[2]) - centre.z;
        const double dx = static_cast<double>(c[0]) - centre.x;
        const double d = dz * dz + dy * dy + dx * dx;
        if (d > best)
            best = static_cast<float>(d);
    }
    radius = static_cast<float>(std::sqrt(static_cast<double>(best)));
    const float ex = max.x - min.x;
    const float ey = max.y - min.y;
    const float ez = max.z - min.z;
    extent.z = ez;
    extent.x = ex;
    extent.y = ey;
    dirty = 0;
}
