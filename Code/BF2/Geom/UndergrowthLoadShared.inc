// rend-rewrite M5.6: the undergrowth's type constructor, its sway tables and its Undergrowth.dat
// reader (UndergrowthSystemLoad.cpp). Moved unchanged so that both flavours build the same bodies:
// UndergrowthSystemLoad.cpp includes this, and so does the Vulkan flavour's undergrowth adapter
// (Code/RendVk/Adapter/Undergrowth.cpp). The including unit supplies the loader's helpers
// (UndergrowthLoadHelpers.inc). Not a translation unit.

// UndergrowthType's constructor: the three strings, CrossSize (1, 1),
// RandomSizeScale (1, 1), SlopeRange (0, 1), Skew false, Density 0.01 (0x3C23D70A), Variation 0.2
// (0x3E4CCCCD), TerrainColorScale 1, TypeSwayScale 1, and the three vectors' pointers zeroed (their
// allocator words are not written). Callers: the cfg reader's "Type" arm 0x1014BC76 and loadDat's
// resize temporary 0x1014B6F4.

// PE 0x10148070
UndergrowthType::UndergrowthType()
    : density(0.01f)
    , variation(0.2f)
    , terrainColorScale(1.0f)
    , typeSwayScale(1.0f)
    , skew(false)
{
    size.x = 1.0f;
    size.y = 1.0f;
    randomSizeScale.x = 1.0f;
    randomSizeScale.y = 1.0f;
    slopeRange.x = 0.0f;
    slopeRange.y = 1.0f;
}


// Generates sixteen sway speed, amplitude, and phase entries from the object's RNG.
// Runs before configuration parsing, so new Sway settings affect the next load.

// PE 0x10145E40
void UndergrowthSystem::initSwayTables()
{
    for (int i = 0; i < 16; ++i)
    {
        int r = (static_cast<int>(lcgrandStep(&m_random.m_seed) | 0x80u) >> 7) + 1;
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
        // [CHOSEN, not recovered] FILD products stay wide until the table-entry stores.
        m_windSpeed[i] = bf2x87::store(bf2x87::Real(r) * m_swaySpeedDiff
            * 5.96046448e-08f + m_swaySpeed);
#else
        m_windSpeed[i] = static_cast<float>(r) * m_swaySpeedDiff * 5.96046448e-08f + m_swaySpeed;
#endif
        r = (static_cast<int>(lcgrandStep(&m_random.m_seed) | 0x80u) >> 7) + 1;
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
        m_windAmplitude[i] = bf2x87::store(bf2x87::Real(r) * m_swayScaleDiff
            * 5.96046448e-08f + m_swayScale);
#else
        m_windAmplitude[i] = static_cast<float>(r) * m_swayScaleDiff * 5.96046448e-08f + m_swayScale;
#endif
        r = (static_cast<int>(lcgrandStep(&m_random.m_seed) | 0x80u) >> 7) + 1;
        m_windPhase[i] = static_cast<float>(r) * 3.74507039e-07f;
    }
}


// Loads baked material/type records and geometry from Undergrowth.dat.
// Requires a complete valid file; individual read results and counts are unchecked.

bool UndergrowthSystem::loadDat(const std::string& levelPath)
{
    renddx9abi::HostStream* const file = openFile(concat(levelPath, "Undergrowth.dat"), 2, 0);
    if (!file)
        return false;

    unsigned int version;                                                    // [ebp-1Ch]
    unsigned int materialCount;                                              // [ebp-18h]
    file->read(&version, 4);
    file->read(&materialCount, 4);
    m_materials.resize(materialCount);

    for (unsigned int m = 0; m < m_materials.size(); ++m)
    {
        UndergrowthMaterial& material = m_materials[m];
        readString(file, material.name);
        file->read(&material.id, 4);
        file->read(&material.generalHeight, 4);
        unsigned int typeCount = 0;
        file->read(&typeCount, 4);
        material.types.resize(typeCount);

        for (unsigned int t = 0; t < material.types.size(); ++t)
        {
            UndergrowthType& type = material.types[t];
            readString(file, type.name);
            readString(file, type.mesh);
            readString(file, type.texture);
            file->read(&type.size, 8);
            file->read(&type.randomSizeScale, 8);
            file->read(&type.slopeRange, 8);
            file->read(&type.density, 4);
            type.density = clampRange(type.density, 0.01f, 10.0f);
            file->read(&type.variation, 4);
            type.variation = clampRange(type.variation, -1.0f, 1.0f);
            file->read(&type.terrainColorScale, 4);
            if (version >= 2u)                                               // unsigned (jb)
                file->read(&type.typeSwayScale, 4);
            file->read(&type.skew, 1);

            unsigned int count = 0;
            file->read(&count, 4);
            type.vertices.resize(count);
            file->read(type.vertices.data(), count * 24u);
            count = 0;
            file->read(&count, 4);
            type.indices.resize(count);
            file->read(type.indices.data(), count * 2u);
            count = 0;
            file->read(&count, 4);
            type.materials.resize(count);
            file->read(type.materials.data(), count * 4u);
        }
    }

    file->release();                                                         // stream +0x08
    return true;
}
