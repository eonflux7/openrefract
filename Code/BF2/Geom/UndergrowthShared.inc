// rend-rewrite M5.6: the undergrowth's object, its small slots and its density queries, from
// UndergrowthSystem.cpp and UndergrowthSystemRender.cpp (worldToDensityCell). Moved unchanged so that
// both flavours build the same bodies: UndergrowthSystem.cpp includes this, and so does the Vulkan
// flavour's undergrowth adapter (Code/RendVk/Adapter/Undergrowth.cpp). The including unit supplies
// clampRange and heightmapCluster. Not a translation unit.

// the constructor. Field order as the instruction stream stores it. Members the shipped
// constructor does NOT write are left out of the list: m_patchVertexCount / m_patchIndexCount (+0x58),
// m_terrain (+0xD8), the cell-grid words (+0xE0..+0xE8), the wind speed/amplitude/phase tables
// (+0x10C..+0x1C8), m_heightmap (+0x568) and the density map's size (+0x578).
// The atlas is allocated last, after every field is set.

// PE 0x1014AD40
UndergrowthSystem::UndergrowthSystem()
    : m_refCount(1)
    , m_test(1)
    , m_test2(20.0f)
    , m_loaded(false)
    , m_loadStarted(false)
    , m_enabled(true)
    , m_pad013(0)
    , m_levelPath()
    , m_viewDistance(50.0f)
    , m_viewDistanceFadeScale(0.5f)
    , m_viewDistanceHeightScale(0.4f)
    , m_viewDistanceHeight2Scale(0.4f)
    , m_viewDistanceStreamingScale(1.0f)
    , m_patchSubdivide(15)
    , m_swaySpeed(1.0f)
    , m_swaySpeedDiff(0.2f)
    , m_swayScale(0.15f)
    , m_swayScaleDiff(0.01f)
    , m_densityMap(0)
    , m_atlasTexture(0)
    , m_effect(0)
    , m_paramTexLayer0(0), m_paramTexLayer1(0), m_paramTexLayer2(0), m_param078(0)
    , m_paramWorldViewProjection(0), m_paramWorldView(0), m_paramPosOffsetAndScale(0)
    , m_paramTerrainTexCoordScaleAndOffset(0), m_paramCameraPos(0), m_paramSwayOffset(0)
    , m_paramFadeAndHeightScaleOffset(0), m_paramSunColor(0), m_paramGIColor(0)
    , m_paramStaticPointColor(0), m_paramFogRange(0), m_paramFogColor(0)
    , m_paramAmbientIlluminationRange(0), m_paramWaterFogRange(0), m_paramWaterFogColor(0)
    , m_paramPointLightPosAtten(0), m_paramPointLightColor(0), m_paramAlphaRef(0)
    , m_paramTransparencyX8(0), m_paramCameraToWater(0), m_paramShadowMap(0)
    , m_paramShadowProjMatrix(0), m_paramShadowTrapMatrix(0)
    , m_lightingScale(1.8f)
    , m_cells(0)
    , m_patchCount(0)
    , m_patches(0)
    , m_materials()
    , m_alphaRef(0.15f)
    , m_atlas(0)
    , m_random()
{
    m_lastRebuildPosition.x = 0.0f;                                          // +0x2F4..+0x2FC
    m_lastRebuildPosition.y = 0.0f;
    m_lastRebuildPosition.z = 0.0f;
    static_assert(sizeof(m_profilerStat) >= sizeof(dx9rend::QueueProfiler),
                  "Undergrowth profiler storage must fit this compiler's STL layout");
    new (&m_profilerStat) dx9rend::QueueProfiler(std::string("Undergrowth"));
    m_invHeightmapScale.x = 0.0f;                                            // +0x56C..+0x574
    m_invHeightmapScale.y = 0.0f;
    m_invHeightmapScale.z = 0.0f;
    m_dynamicShadowsEnable = true;
    m_simpleShaderEnable = false;
    m_zPassPatchCount = 0;
    m_viewDistanceScale = 1.0f;
    m_viewDistanceFade = 0.2f;
    m_editorMode = false;

    // 0x1014AF31..0x1014AF73: `new TextureAtlas` - engineAlloc(0x14), and the constructor only on a
    // non-null block.
    void* const storage = ::renddx9abi::engineAlloc(sizeof(dx9rend::TextureAtlas));
    m_atlas = storage ? dx9rend::textureAtlasCtor(storage) : 0;
}

void UndergrowthSystem::operator delete(void* memory)
{
    ::renddx9abi::engineFree(memory);
}

// The IBase quartet.

void UndergrowthSystem::addRef()                  // ICF_incrementDwordAt0x4, 0x1000CB20
{
    ++m_refCount;
}

int UndergrowthSystem::getRef()                   // ICF_getDwordAt0x4, 0x101A9A10
{
    return m_refCount;
}

// decrement, and at zero dispatch the scalar deleting destructor (slot +0x70, flag 1).
int UndergrowthSystem::release()
{
    const int remaining = --m_refCount;
    if (remaining == 0)
        delete this;
    return remaining;
}

// IBase (1) and IID_IUndergrowthSystem (0xB801DCFF, dword_1021AE90) answer `this`.
// PE 0x10151ED0
void* UndergrowthSystem::queryInterface(unsigned int iid) const
{
    if (iid == 1)
        return const_cast<UndergrowthSystem*>(this);
    return iid != 0xB801DCFFu ? 0 : const_cast<UndergrowthSystem*>(this);
}

// The small slots.

bool UndergrowthSystem::isLoaded() const { return m_loaded; }                    // +0x14

// PE 0x10145A20. +0x24, the wind. For each of the sixteen waves: advance the phase by speed * time and
// wrap it into [0, 2pi) with fmod against the double 6.2831854820251465 (dbl_1020AAE8, the float 2pi
// widened); then x/y = amplitude * sin/cos(phase) and z/w are multiplied by the amplitude IN place -
// every frame, so they compound. Transcribed, not tidied.
void UndergrowthSystem::update(float time)
{
    for (int i = 0; i < 16; ++i)
    {
        const float phase = static_cast<float>(
            std::fmod(static_cast<double>(time * m_windSpeed[i] + m_windPhase[i]),
                      6.2831854820251465));
        m_windPhase[i] = phase;
        const float amplitude = m_windAmplitude[i];
        UndergrowthWindWave& wave = m_windWaves[i];
        wave.x = std::sin(phase);                                            // fsincos
        wave.y = std::cos(phase);
        wave.x = amplitude * wave.x;
        wave.y = amplitude * wave.y;
        wave.z = amplitude * wave.z;
        wave.w = amplitude * wave.w;
    }
}

// +0x28, the GeneralHeight of the material painted under (x, z) - the first material
// whose id matches the density byte, 0 when none does.
// PE 0x10147990
float UndergrowthSystem::getTypeHeightAt(float x, float z)
{
    const int id = densityAt(x, z);
    for (unsigned int i = 0; m_materials.data() && i < m_materials.size(); ++i)
    {
        if (m_materials[i].id == id)
            return m_materials[i].generalHeight;
    }
    return 0.0f;
}

// +0x2C, how far the grass reaches above `position`, faded out with the viewer distance.
//   * unloaded -> 0;
//   * the four corner materials' GeneralHeight, bilinear in the density cell;
//   * fade = (|viewer - position| - h2 * dist) / ((1 - h2) * dist), clamped 0..1 (h2 =
//     ViewDistanceHeight2Scale, dist = ViewDistance);
//   * result = fade * height - (position.y - terrain height); negative results become 0.
// The cluster's getPrimaryHeightmap (+0x40) is called and its result discarded, as shipped.
// PE 0x10147A20
float UndergrowthSystem::getGrassHeightAbove(const Vec3& position, const Vec3& viewer)
{
    if (!m_loaded)
        return 0.0f;

    world::IHeightmapCluster* const cluster = heightmapCluster();
    cluster->getPrimaryHeightmap();                                          // +0x40, discarded
    const float groundY = cluster->getHeightInWorldCoords(position.x, position.z);   // +0x6C

    int ids[4];
    float fracX, fracZ;
    densityCornersAt(position.x, position.z, ids, &fracX, &fracZ);

    float heights[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    for (int corner = 0; corner < 4; ++corner)
    {
        for (unsigned int i = 0; m_materials.data() && i < m_materials.size(); ++i)
        {
            if (m_materials[i].id == ids[corner])
            {
                heights[corner] = m_materials[i].generalHeight;
                break;
            }
        }
    }

#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    // [CHOSEN, not recovered] The x distance and first interpolation have float stores;
    // the y/z distances and the second interpolation remain in x87 registers.
    typedef bf2x87::Real Real;
    const float top = bf2x87::store((Real(heights[1]) - heights[0]) * fracX + heights[0]);
    const float dx = bf2x87::store(Real(viewer.x) - position.x);
    const Real dy = Real(viewer.y) - position.y;
    const Real dz = Real(viewer.z) - position.z;
    const Real distance = bf2x87::squareRoot(dz * dz + Real(dx) * dx + dy * dy);
    const float quotient = bf2x87::store(
        (distance - Real(m_viewDistanceHeight2Scale) * m_viewDistance)
        / ((Real(1.0f) - m_viewDistanceHeight2Scale) * m_viewDistance));
    const float fade = clampRange(quotient, 0.0f, 1.0f);
    const Real height = ((Real(heights[3]) - heights[2]) * fracX + heights[2] - top) * fracZ + top;
    const Real result = height * fade - (Real(position.y) - groundY);
    if (bf2x87::less(result, Real(0.0f)))
        return 0.0f;
    return bf2x87::store(result);
#else
    const float top = (heights[1] - heights[0]) * fracX + heights[0];
    const float dx = viewer.x - position.x;
    const float dy = viewer.y - position.y;
    const float dz = viewer.z - position.z;
    const float distance = std::sqrt(dz * dz + dx * dx + dy * dy);
    const float fade = clampRange(
        (distance - m_viewDistanceHeight2Scale * m_viewDistance)
            / ((1.0f - m_viewDistanceHeight2Scale) * m_viewDistance),
        0.0f, 1.0f);
    const float height = ((heights[3] - heights[2]) * fracX + heights[2] - top) * fracZ + top;
    const float result = fade * height - (position.y - groundY);
    if (result < 0.0f)
        return 0.0f;
    return result;
#endif
}

// PE 0x10145E20
void UndergrowthSystem::setEnabled(bool enabled) { m_enabled = enabled; }           // +0x30
bool UndergrowthSystem::getEnabled() const { return m_enabled; }                    // +0x34
// PE 0x10151F00
void UndergrowthSystem::setDynamicShadowsEnable(bool enable) { m_dynamicShadowsEnable = enable; }
bool UndergrowthSystem::getDynamicShadowsEnable() const { return m_dynamicShadowsEnable; }
bool UndergrowthSystem::getSimpleShaderEnable() const { return m_simpleShaderEnable; }
// PE 0x10151F20
void UndergrowthSystem::setZPassPatchCount(unsigned int count) { m_zPassPatchCount = count; }
unsigned int UndergrowthSystem::getZPassPatchCount() const { return m_zPassPatchCount; }
float UndergrowthSystem::getViewDistance() const { return m_viewDistance; }         // +0x64
// PE 0x10151F50
void UndergrowthSystem::setViewDistanceScale(float scale)                           // +0x68
{
    m_viewDistanceScale = clampRange(scale, 0.0f, 1.0f);
}
float UndergrowthSystem::getViewDistanceScale() const { return m_viewDistanceScale; }

// Base editor hooks intentionally do nothing; the editor subclass supplies behavior.
void UndergrowthSystem::editorHook50() {}
void UndergrowthSystem::editorHook54() {}
void UndergrowthSystem::editorHook58(int) {}
void UndergrowthSystem::editorPaint(float, float, float, int) {}
void UndergrowthSystem::editorHook60() {}

// +0x74, the image's shared `return 0`.
bool UndergrowthSystem::isEditable() const { return false; }

// The two density queries. worldToDensityCell (0x10145B90) is the render path's.


// PE 0x10145C60. The density byte of the cell under (x, z), bounded by the map's own size
// (+0x578 x +0x57C); 0 outside.
int UndergrowthSystem::densityAt(float x, float z)
{
    int col, row;
    float fracX, fracZ;
    worldToDensityCell(x, z, &col, &row, &fracX, &fracZ);
    if (col < 0)
        return 0;
    if (col >= m_densityWidth || row < 0 || row >= m_densityHeight)
        return 0;
    return m_densityMap[row * m_densityWidth + col];
}

// the four density bytes around (x, z) - (c, r), (c+1, r), (c, r+1), (c+1, r+1) - each 0
// outside the map, plus the fractions. The bounds AND the row stride here come from the primary
// heightmap's size (getPrimaryHeightmap()->getSize), not from the density map's own +0x578/+0x57C.
// PE 0x10145CD0
void UndergrowthSystem::densityCornersAt(float x, float z, int ids[4], float* fracX, float* fracZ)
{
    world::IHeightmapCluster* const cluster = heightmapCluster();
    world::IHeightmap* const heightmap = cluster->getPrimaryHeightmap();     // +0x40
    int width, height;
    heightmap->getSize(width, height);                                       // IHeightmap +0x2C

    int col, row;
    worldToDensityCell(x, z, &col, &row, fracX, fracZ);

    const bool colIn  = col >= 0 && col < width;
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    // [CHOSEN, not recovered] LEA wraps at 32 bits even for an invalid conversion result.
    const int nextCol = bf2x87::lowWord(static_cast<std::int64_t>(col) + 1);
    const int nextRow = bf2x87::lowWord(static_cast<std::int64_t>(row) + 1);
#else
    const int nextCol = col + 1;
    const int nextRow = row + 1;
#endif
    const bool col1In = nextCol >= 0 && nextCol < width;
    const bool rowIn  = row >= 0 && row < height;
    const bool row1In = nextRow >= 0 && nextRow < height;
    ids[0] = (colIn && rowIn)   ? m_densityMap[width * row + col] : 0;
    ids[1] = (col1In && rowIn)  ? m_densityMap[width * row + col + 1] : 0;
    ids[2] = (colIn && row1In)  ? m_densityMap[width * (row + 1) + col] : 0;
    ids[3] = (col1In && row1In) ? m_densityMap[width * (row + 1) + col + 1] : 0;
}


// the reflection factory. As in every factory of this image, the allocation's null
// result only skips the constructor; queryInterface is then dispatched through the (possibly null)
// pointer regardless. Preserved.

IBase* __fastcall createUndergrowthSystem(unsigned int iid, IBase* outer)
{
    if (outer)
        return 0;
    void* const storage = ::renddx9abi::engineAlloc(sizeof(UndergrowthSystem));
    UndergrowthSystem* const self = storage ? new (storage) UndergrowthSystem() : 0;
    void* const itf = self->queryInterface(iid);
    if (!itf)
        self->release();
    return static_cast<IBase*>(itf);
}

// worldToDensityCell - 0x10145B90 (203 B, retn 18h). World x/z to a density-map texel and the
// fractions within it. The map is centred: the texel is floor(p * invScale) + size / 2.

// Uses an unsigned half-size shift and signed bounds tests. The far edge is accepted here;
// consumers reject coordinates at size. z retains x87 precision while x is rounded to float.

// PE 0x10145B90
void UndergrowthSystem::worldToDensityCell(float x, float z, int* col, int* row, float* fracX,
                                           float* fracZ)
{
    const float scaledX = x * m_invHeightmapScale.x;
    const float scaledZ = z * m_invHeightmapScale.z;
    const float floorX = static_cast<float>(std::floor(static_cast<double>(scaledX)));
    const double floorZ = std::floor(static_cast<double>(scaledZ));
    *fracX = scaledX - floorX;
    *fracZ = static_cast<float>(static_cast<double>(scaledZ) - floorZ);
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    *col = bf2x87::toIntTruncate(floorX);
#else
    *col = static_cast<int>(floorX);
#endif
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    *row = bf2x87::toIntTruncate(floorZ);
#else
    *row = static_cast<int>(floorZ);
#endif
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    // [CHOSEN, not recovered] ADD keeps its low 32 bits, including integer-indefinite input.
    *col = bf2x87::lowWord(static_cast<std::int64_t>(*col)
        + (static_cast<unsigned int>(m_densityWidth) >> 1));
    *row = bf2x87::lowWord(static_cast<std::int64_t>(*row)
        + (static_cast<unsigned int>(m_densityHeight) >> 1));
#else
    *col += static_cast<int>(static_cast<unsigned int>(m_densityWidth) >> 1);
    *row += static_cast<int>(static_cast<unsigned int>(m_densityHeight) >> 1);
#endif
    if (*col > m_densityWidth || *col < 0)
        *col = 0;
    if (*row > m_densityHeight || *row < 0)
        *row = 0;
}
