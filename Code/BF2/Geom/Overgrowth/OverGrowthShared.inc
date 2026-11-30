// The overgrowth's shadow-map sampling and the basis helper the light manager shares: the bodies
// both flavours build. Included inside namespace geom by OverGrowthCells.cpp and by the Vulkan
// flavour's overgrowth adapter (Code/RendVk/Adapter/Overgrowth.cpp); not a translation unit of its
// own. The including file supplies OverGrowth.h, Physics/Heightmap.h, RendDX9/RendDX9Math.h and
// <cmath>.

// sub_100C8820 - re-orthonormalise a basis keeping its y row: normalise rows 1 and 2 (sub_100777A0),
// row0 = row1 x row2, row2 = row0 x row1 (from the new row0). Operand order as the fmul pairs read;
// each component's two products and their difference stay on the x87 stack until the store. The
// directional shadow pass (XpLightManager.cpp) uses it as well.
void orthonormalizeKeepingY(Mat4& matrix)
{
    using rendmath::ld;
    using rendmath::st;
    Vec3& row0 = *reinterpret_cast<Vec3*>(&matrix.m[0]);
    Vec3& row1 = *reinterpret_cast<Vec3*>(&matrix.m[4]);
    Vec3& row2 = *reinterpret_cast<Vec3*>(&matrix.m[8]);
    rendmath::normalize(row1);
    rendmath::normalize(row2);
    row0.x = st(ld(row2.z) * ld(row1.y) - ld(row2.y) * ld(row1.z));
    row0.y = st(ld(row1.z) * ld(row2.x) - ld(row2.z) * ld(row1.x));
    row0.z = st(ld(row2.y) * ld(row1.x) - ld(row1.y) * ld(row2.x));
    row2.x = st(ld(row1.z) * ld(row0.y) - ld(row1.y) * ld(row0.z));
    row2.y = st(ld(row1.x) * ld(row0.z) - ld(row1.z) * ld(row0.x));
    row2.z = st(ld(row1.y) * ld(row0.x) - ld(row1.x) * ld(row0.y));
}

// sub_100C88F0 (retn 18h) - world (x, z) to shadow/density map coordinates through the primary
// heightmap's scale (+0xA8, IHeightmap::getScale called twice, as shipped). The integer part is the
// floor, re-centred by width/2 (unsigned shr); the fraction goes out separately.
// The clamp allows index == width (`cmp; ja` then `test; jge`): an index one past the row is not
// rejected here. Preserved.
void shadowCoords(OverGrowth* self, float x, float z, int* ix, int* iz, float* fx, float* fz)
{
    world::IHeightmap* const heightmap = self->m_heightmap;
    const float scaledX = x / heightmap->getScale().x;               // vslot +0x54, 0x100C88FC
    const float scaledZ = z / heightmap->getScale().z;               // vslot +0x54 again, 0x100C8911
    const float floorX = static_cast<float>(std::floor(static_cast<double>(scaledX)));
    const float floorZ = static_cast<float>(std::floor(static_cast<double>(scaledZ)));
    *fx = scaledX - floorX;
    *fz = scaledZ - floorZ;
    *ix = static_cast<int>(floorX);
    *iz = static_cast<int>(floorZ);
    *ix = static_cast<int>(static_cast<unsigned int>(*ix) + (self->m_mapWidth >> 1));
    *iz = static_cast<int>(static_cast<unsigned int>(*iz) + (self->m_mapHeight >> 1));
    if (static_cast<unsigned int>(*ix) > self->m_mapWidth || *ix < 0)
        *ix = 0;
    if (static_cast<unsigned int>(*iz) > self->m_mapHeight || *iz < 0)
        *iz = 0;
}

// sub_100C92F0 (retn 8) - the bilinear shadow-map value at (x, z): four taps (byte * 1/255,
// flt_101E2B98 = 0x3B808081; a tap outside the map is 0), blended ((s10 - s00) * fx + s00) and
// ((s11 - s01) * fx + s01), then ((b - a) * fz + a). Also reached from the load half's addStaticObjects
// (OverGrowthLoad.cpp).
float sampleShadow(OverGrowth* self, float x, float z)
{
    int ix;
    int iz;
    float fx;
    float fz;
    shadowCoords(self, x, z, &ix, &iz, &fx, &fz);
    const float k = 0.003921568859368563f;
    const unsigned char* const shadow = self->m_shadowMap;
    const unsigned int width = self->m_mapWidth;
    const unsigned int height = self->m_mapHeight;
    const int ix1 = ix + 1;
    const int iz1 = iz + 1;
    float s00 = 0.0f;
    if (ix >= 0 && static_cast<unsigned int>(ix) < width && iz >= 0 && static_cast<unsigned int>(iz) < height)
        s00 = static_cast<float>(shadow[width * iz + ix]) * k;
    float s10 = 0.0f;
    if (ix1 >= 0 && static_cast<unsigned int>(ix1) < width && iz >= 0 && static_cast<unsigned int>(iz) < height)
        s10 = static_cast<float>(shadow[width * iz + ix + 1]) * k;
    float s01 = 0.0f;
    if (ix >= 0 && static_cast<unsigned int>(ix) < width && iz1 >= 0 && static_cast<unsigned int>(iz1) < height)
        s01 = static_cast<float>(shadow[width * iz1 + ix]) * k;
    float s11 = 0.0f;
    if (ix1 >= 0 && static_cast<unsigned int>(ix1) < width && iz1 >= 0 && static_cast<unsigned int>(iz1) < height)
        s11 = static_cast<float>(shadow[width * iz1 + ix + 1]) * k;
    const float a = (s10 - s00) * fx + s00;
    const float b = (s11 - s01) * fx + s01;
    return (b - a) * fz + a;
}
