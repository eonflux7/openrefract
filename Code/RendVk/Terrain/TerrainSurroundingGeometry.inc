// rend-rewrite M2.9: the Vulkan Terrain::loadSurroundingPatches and the surrounding ring's shared
// geometry. Included by Code/BF2/Geom/Terrain.cpp in place of Geom/TerrainSurroundingGeometry.inc;
// not a translation unit of its own.
//
// The D3D9 bodies with their buffers replaced: the side and corner grids are generated and packed
// exactly as the D3D9 bodies write them, into host memory, and uploaded into pool ranges
// (m_gpuGeometry, Terrain/Terrain.h); uploadSurroundingVertices and uploadSurroundingIndices write
// into that memory instead of a locked buffer. The third side buffer, which D3D9 creates and never
// fills, is not made. The D3D9 buffer members stay null. Since the patches load before the ring,
// loadSurroundingPatches ends by logging the terrain's loaded geometry. Design: docs/rend-rewrite/
// (M2.9).

// sub_100D8BA0 - the surrounding ring: slot indices until -1, the ring geometry built once
// (slot +0xCC) before the first one.
// PE 0x100D8BA0
void Terrain::loadSurroundingPatches(TerrainRawReader& reader)
{
    int slot = 0;
    reader.readU32(&slot);
    while (slot != -1)
    {
        if (!m_surroundingBuilt)
        {
            buildSurroundingGeometry();                                           // vslot +0xCC
            m_surroundingBuilt = 1;
        }
        void* const storage = ::renddx9abi::engineAlloc(sizeof(SurroundingPatch));  // retail 0x168
        SurroundingPatch* const patch = storage ? new (storage) SurroundingPatch(this) : 0;
        m_surrounding[slot] = patch;
        patch->load(slot, reader);
        reader.readU32(&slot);
    }

    uint64_t patchBytes = 0;
    for (int i = 0; i < m_patchCount * m_patchCount; ++i)
        if (m_patches[i])
            patchBytes += m_patches[i]->m_gpuGeometry.vertices.size;
    uint32_t ringPatches = 0;
    uint64_t ringBytes = 0;
    for (int s = 0; s < 8; ++s)
        if (m_surrounding[s])
        {
            ++ringPatches;
            ringBytes += m_surrounding[s]->m_gpuGeometry.vertices.size;
        }
    ::rendvk::terrain::logLoad(m_gpuGeometry, m_compactVertices != 0, static_cast<uint32_t>(m_patchCount * m_patchCount),
                               patchBytes, ringPatches, ringBytes);
}


// sub_100DE740 - the ring grid generator: vertices (x, z, u, v) over [x0..x1] x [z0..z1] at the
// given steps into `vertices` (16-byte records), and the two triangles per cell as u32 indices
// into `indices`, offset by the vertices already present.

void Terrain::generateSurroundingGrid(int x0, int z0, int x1, int z1, int stepX, int stepZ,
                                      std::vector<int>& indices,
                                      std::vector<TerrainSurroundingVertex>& vertices)
{
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    const int   spanInt = bf2x87::toIntTruncate(m_primaryWorldScale.x) * (m_heightmapSizeX - 1);
#else
    const int   spanInt = static_cast<int>(m_primaryWorldScale.x) * (m_heightmapSizeX - 1);
#endif
    const float span    = static_cast<float>(spanInt);
    const unsigned int firstVertex = static_cast<unsigned int>(vertices.size());

    for (int z = z0; z < z1 + 1; z += stepZ)
    {
        const float zf = static_cast<float>(z);
        for (int x = x0; x < x1 + 1; x += stepX)
        {
            const float xf = static_cast<float>(x);
            TerrainSurroundingVertex v;
            v.x = xf;
            v.z = zf;
            v.u = static_cast<float>(static_cast<double>(xf) * m_secondaryWorldScale.x / span);
            v.v = static_cast<float>(static_cast<double>(zf) * m_secondaryWorldScale.z / span);
            vertices.push_back(v);
        }
    }

    const int rows = (z1 - z0) / stepZ;
    const int cols = (x1 - x0) / stepX;
    for (int row = 0; row < rows; ++row)
    {
        int nextRow = (cols + 1) * (row + 1) + static_cast<int>(firstVertex) + 1;
        int current = row * (cols + 1) + static_cast<int>(firstVertex) + 1;
        for (int col = 0; col < cols; ++col)
        {
            const int a = current;
            const int b = current + cols;
            const int c = current - 1;
            const int d = nextRow;
            indices.push_back(a);
            indices.push_back(b);
            indices.push_back(c);
            indices.push_back(a);
            indices.push_back(d);
            indices.push_back(b);
            ++nextRow;
            ++current;
        }
    }
}


// (slot +0xCC) - the surrounding ring's shared geometry: the side grid (three strips of
// falling resolution away from the terrain edge, "Terrain_Surrounding") and the corner grid (five
// blocks growing from the corner, "TerrainEditable"), each a vertex/index buffer pair, plus a
// third vertex buffer that is created and never filled.

void Terrain::buildSurroundingGeometry()
{
    ::rendvk::terrain::release(m_gpuGeometry.sideVertices);
    ::rendvk::terrain::release(m_gpuGeometry.cornerVertices);
    ::rendvk::terrain::release(m_gpuGeometry.sideIndices);
    ::rendvk::terrain::release(m_gpuGeometry.cornerIndices);

#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    const int span = bf2x87::toIntTruncate(
        static_cast<double>(m_heightmapSizeX - 1) * m_primaryWorldScale.x / m_secondaryWorldScale.x);
#else
    const int span = static_cast<int>(
        static_cast<double>(m_heightmapSizeX - 1) * m_primaryWorldScale.x / m_secondaryWorldScale.x);
#endif
    const int quarter = span / 4;
    const int half    = span / 2;

    std::vector<TerrainSurroundingVertex> vertices;
    std::vector<int> indices;
    generateSurroundingGrid(0, 0,       span, quarter, 1, 1, indices, vertices);
    generateSurroundingGrid(0, quarter, span, half,    2, 2, indices, vertices);
    generateSurroundingGrid(0, half,    span, span,    4, 4, indices, vertices);

    const unsigned int stride = m_halfFloatSurrounding ? 8u : 12u;
    std::vector<unsigned char> bytes;
    unsigned int vertexCount = static_cast<unsigned int>(vertices.size());
    bytes.assign(vertexCount * stride, 0);
    uploadSurroundingVertices(bytes.data(), vertices);
    m_gpuGeometry.sideVertices = ::rendvk::terrain::upload(bytes.data(), bytes.size(), "Terrain_Surrounding");
    m_sideVertexCount = static_cast<unsigned int>(vertices.size());

    unsigned int indexCount = static_cast<unsigned int>(indices.size());
    bytes.assign(2u * indexCount, 0);
    uploadSurroundingIndices(bytes.data(), indices);
    m_gpuGeometry.sideIndices = ::rendvk::terrain::upload(bytes.data(), bytes.size(), "Terrain_Surrounding indices");
    m_sideIndexCount = static_cast<unsigned int>(indices.size());

    vertices.clear();                                                             // the side grid is done
    indices.clear();

    generateSurroundingGrid(0,       0,       quarter, quarter, 1, 1, indices, vertices);
    generateSurroundingGrid(quarter, 0,       half,    quarter, 2, 2, indices, vertices);
    generateSurroundingGrid(0,       quarter, half,    half,    2, 2, indices, vertices);
    generateSurroundingGrid(half,    0,       span,    half,    4, 4, indices, vertices);
    generateSurroundingGrid(0,       half,    span,    span,    4, 4, indices, vertices);

    vertexCount = static_cast<unsigned int>(vertices.size());
    bytes.assign(vertexCount * stride, 0);
    uploadSurroundingVertices(bytes.data(), vertices);
    m_gpuGeometry.cornerVertices = ::rendvk::terrain::upload(bytes.data(), bytes.size(), "TerrainEditable");
    m_cornerVertexCount = static_cast<unsigned int>(vertices.size());

    indexCount = static_cast<unsigned int>(indices.size());
    bytes.assign(2u * indexCount, 0);
    uploadSurroundingIndices(bytes.data(), indices);
    m_gpuGeometry.cornerIndices = ::rendvk::terrain::upload(bytes.data(), bytes.size(), "TerrainEditable indices");
    m_cornerIndexCount = static_cast<unsigned int>(indices.size());
}

// The two upload loops 0x100DEAB0 runs twice: x and z as shorts (SHORT2), then u and v as halves
// (+0x3A8 set) or floats; indices as the low halves of the u32 records. Here the first argument is
// the host memory the bytes go to, sized for them, not a D3D9 buffer.
void Terrain::uploadSurroundingVertices(void* vertexBuffer,
                                        const std::vector<TerrainSurroundingVertex>& vertices)
{
    unsigned char* dst = static_cast<unsigned char*>(vertexBuffer);
    if (dst)
    {
        const unsigned int count = static_cast<unsigned int>(vertices.size());
        for (unsigned int i = 0; i < count; ++i)
        {
            const TerrainSurroundingVertex& src = vertices[i];
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
            reinterpret_cast<short*>(dst)[0] = static_cast<short>(bf2x87::toInt64Truncate(src.x));
            reinterpret_cast<short*>(dst)[1] = static_cast<short>(bf2x87::toInt64Truncate(src.z));
#else
            reinterpret_cast<short*>(dst)[0] = static_cast<short>(static_cast<long long>(src.x));
            reinterpret_cast<short*>(dst)[1] = static_cast<short>(static_cast<long long>(src.z));
#endif
            if (m_halfFloatSurrounding)
            {
                float u = src.u;
                float v = src.v;
                D3DXFloat32To16Array(reinterpret_cast<D3DXFLOAT16*>(dst + 4), &u, 1);
                D3DXFloat32To16Array(reinterpret_cast<D3DXFLOAT16*>(dst + 6), &v, 1);
                dst += 8;
            }
            else
            {
                reinterpret_cast<float*>(dst)[1] = src.u;
                reinterpret_cast<float*>(dst)[2] = src.v;
                dst += 12;
            }
        }
    }
}

void Terrain::uploadSurroundingIndices(void* indexBuffer, const std::vector<int>& indices)
{
    unsigned short* const dst = static_cast<unsigned short*>(indexBuffer);
    if (dst)
    {
        const unsigned int count = static_cast<unsigned int>(indices.size());
        for (unsigned int i = 0; i < count; ++i)
            dst[i] = static_cast<unsigned short>(indices[i]);                    // the record's low half
    }
}
