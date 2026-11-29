// rend-rewrite M2.9: the Vulkan QuadPatchDetailLayer and QuadPatch from construction to load.
// Included by Code/BF2/Geom/QuadPatch.cpp in place of Geom/QuadPatchLoad.inc; not a translation
// unit of its own.
//
// The D3D9 bodies with their buffers replaced. A patch's vertices are the bytes the D3D9 body
// writes into its vertex buffer (the file's 20- or 24-byte vertices, the 0x18/0x19 border clear,
// the pre-0x18 assembly), put into one pool range (m_gpuGeometry, Terrain/Terrain.h) that the
// destructor gives back; vertexBuffer stays null. A detail layer's indices are not loaded: the
// Vulkan terrain pass draws every layer of a node in one draw through the LOD index buffer, so the
// layer's index buffer, which only retail's per-layer colour passes draw, is skipped in the file
// (the 0x18+ arm, as the low-quality arm skips it) or freed after its LOD tables are built (the
// pre-0x18 arm), and indexBuffer stays null. The LOD tables, which the culler reads, are loaded as
// in the D3D9 bodies. Design: docs/rend-rewrite/ (M2.9).

// QuadPatchDetailLayer

// PE 0x101BB710
QuadPatchDetailLayer::QuadPatchDetailLayer(Terrain* owner)
{
    indexBuffer = 0;
    legacyIndices = 0;
    indexCount = 0;
    fileWord0C = 0;
    *reinterpret_cast<unsigned int*>(fileBytes10) = 4u;
    selectorX = 0.0f;
    selectorY = 0.0f;
    selectorZ = 0.0f;
    detailIndex = 0;
    fileVec24.x = 0.0f; fileVec24.y = 0.0f; fileVec24.z = 0.0f;
    fileInt30 = 0;
    terrain = owner;
    lodTables = 0;
}

// returns the layer's detail texture index. The low-quality-B arm parses the fields
// and seeks past the tables and indices without keeping any of them.
// PE 0x101BB7C0.
int QuadPatchDetailLayer::load(TerrainRawReader& reader)
{
    Terrain* const t = terrain;
    if (t->m_lowQualityB)
    {
        reader.readU32(&detailIndex);
        reader.readVec3(&fileVec24);
        reader.readU32(&fileInt30);
        reader.readU32(&indexCount);
        reader.readU32(&fileWord0C);
        reader.read(fileBytes10, 4);
        int tableCount = 0;
        reader.readU32(&tableCount);
        const int position = reader.tell();
        reader.seek(0, position + 2 * (static_cast<int>(indexCount) + 12 * tableCount));
        return detailIndex;
    }

    reader.readU32(&detailIndex);
    const int selector = detailIndex % 3;
    selectorZ = (selector == 0) ? 1.0f : 0.0f;
    selectorX = (selector == 2) ? 1.0f : 0.0f;
    selectorY = (selector == 1) ? 1.0f : 0.0f;
    reader.readVec3(&fileVec24);
    reader.readU32(&fileInt30);
    reader.readU32(&indexCount);
    reader.readU32(&fileWord0C);
    reader.read(fileBytes10, 4);

    if (t->m_rawHasVersion && t->m_rawVersion >= 0x18u)
    {
        // N TerrainLodRecords (400 bytes each in retail); record i links to children 1+4i..4+4i
        // while they exist, and reads its three 64-byte rows as (row, row+192) u32 pairs.
        int tableCount = 0;
        reader.readU32(&tableCount);
        lodTables = static_cast<unsigned char*>(::renddx9abi::engineAlloc(static_cast<unsigned int>(kTerrainLodRecordSize * tableCount)));
        int offset = 0;
        int childOffset = kTerrainLodRecordSize;
        int firstChild = 1;
        for (int record = 0; record < tableCount; ++record)
        {
            unsigned char* const table = lodTables + offset;
            unsigned char** const children = reinterpret_cast<TerrainLodRecord*>(table)->children;   // +384
            if (firstChild >= tableCount)
            {
                children[3] = 0; children[2] = 0; children[1] = 0; children[0] = 0;
            }
            else
            {
                children[0] = lodTables + childOffset;
                children[1] = lodTables + childOffset + kTerrainLodRecordSize;
                children[2] = lodTables + childOffset + 2 * kTerrainLodRecordSize;
                children[3] = lodTables + childOffset + 3 * kTerrainLodRecordSize;
            }
            unsigned char* row = table;
            for (int r = 0; r < 3; ++r)
            {
                reader.readU32(row);
                reader.readU32(row + 192);
                row += 64;
            }
            offset += kTerrainLodRecordSize;
            childOffset += 4 * kTerrainLodRecordSize;
            firstChild += 4;
        }
        reader.seek(0, reader.tell() + static_cast<int>(2u * indexCount));
        return detailIndex;
    }

    // The pre-0x18 arm: a host copy of the indices, one zeroed 400-byte record seeded with the
    // count, the legacy table builder, then the upload. 1.50 content never comes here.
    legacyIndices = ::renddx9abi::engineAlloc(2u * indexCount);
    reader.read(legacyIndices, 2u * indexCount);
    void* const storage = ::renddx9abi::engineAlloc(sizeof(TerrainLodRecord));        // 0x190
    if (storage)
        ::memset(storage, 0, sizeof(TerrainLodRecord));
    lodTables = static_cast<unsigned char*>(storage);
    ::memset(lodTables, 0, sizeof(TerrainLodRecord));                             // a second, unguarded clear, as shipped
    *reinterpret_cast<unsigned int*>(lodTables + 192) = indexCount;
    buildLodTableTree(lodTables, 0, t->m_patchSize, 0, 0);
    ::renddx9abi::engineFree(legacyIndices);
    return detailIndex;
}

// PE 0x101BB490. The quadrant argument is passed on recursively but never read.
void QuadPatchDetailLayer::buildLodTableTree(unsigned char* tableBytes, int quadrant,
                                            int size, int x, int z)
{
    (void)quadrant;
    size >>= 1;
    const int stride = terrain->m_patchSize + 1;
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    // [CHOSEN, not recovered] Preserve the retained FILD/FMUL value before the native comparison.
    if (bf2x87::greater(bf2x87::wideExact(terrain->m_culler->param10),
                       bf2x87::mul(bf2x87::wide(size), bf2x87::wide(terrain->m_primaryWorldScale.x))))
#else
    if (static_cast<double>(terrain->m_culler->param10) >
        static_cast<double>(size) * terrain->m_primaryWorldScale.x)
#endif
        return;

    TerrainLodRecord* const table = reinterpret_cast<TerrainLodRecord*>(tableBytes);
    unsigned short* next = static_cast<unsigned short*>(legacyIndices) + table->starts[0][0];
    unsigned int precedingCount = 0;
    for (int childIndex = 0; childIndex < 4; ++childIndex)
    {
        void* const storage = ::renddx9abi::engineAlloc(sizeof(TerrainLodRecord));
        if (storage)
            ::memset(storage, 0, sizeof(TerrainLodRecord));
        TerrainLodRecord* const child = static_cast<TerrainLodRecord*>(storage);
        // The second clear is unguarded in the shipped body.
        ::memset(child, 0, sizeof(TerrainLodRecord));
        table->children[childIndex] = static_cast<unsigned char*>(storage);
        const int childX = (childIndex % 2) * size + x;
        const int childZ = (childIndex / 2) * size + z;
        unsigned int count = 0;
        for (unsigned short* triangle = next;
             triangle < static_cast<unsigned short*>(legacyIndices) +
                            table->starts[0][0] + table->counts[0][0];
             triangle += 3)
        {
            const int x0 = triangle[0] % stride, z0 = triangle[0] / stride;
            if (x0 < childX || x0 > childX + size || z0 < childZ || z0 > childZ + size)
                continue;
            const int x1 = triangle[1] % stride, z1 = triangle[1] / stride;
            if (x1 < childX || x1 > childX + size || z1 < childZ || z1 > childZ + size)
                continue;
            const int x2 = triangle[2] % stride, z2 = triangle[2] / stride;
            if (x2 < childX || x2 > childX + size || z2 < childZ || z2 > childZ + size)
                continue;

            const unsigned short a = triangle[0], b = triangle[1], c = triangle[2];
            triangle[0] = next[0]; triangle[1] = next[1]; triangle[2] = next[2];
            next[0] = a; next[1] = b; next[2] = c;
            next += 3;
            count += 3;
        }
        child->starts[0][0] = table->starts[0][0] + precedingCount;
        precedingCount += count;
        child->counts[0][0] = count;
        buildLodTableTree(table->children[childIndex], childIndex, size, childX, childZ);
    }
}

// 0x101BB750, read in full. The layer's index buffer loses the layer's
// reference and then its BufferManager tracking-set entry - sub_10011A50 on dword_1023B978, which
// releases the set's own reference - so, unlike the Terrain's shared buffers, it is gone when this
// returns. Then the LOD records: the flat array (array free) on 0x18+ content, else the pre-0x18
// record tree. Both version words are compared unsigned (`cmp word ..., 1 / jb`, `..., 18h / jb`).
// The removal is handed the member again, not a copy taken before the release: the same value,
//   compared by value only, even had the release freed it (it cannot while the set holds a ref).
QuadPatchDetailLayer::~QuadPatchDetailLayer()
{
    if (indexBuffer)
    {
        dx9rend::indexBufferRelease(indexBuffer);                                 // --ref, sub_10014300 + free at zero
        dx9rend::bufferManagerRemoveIndexBuffer(indexBuffer);                     // sub_10011A50 (re-read, 0x101BB774)
    }
    Terrain* const t = terrain;
    if (t->m_rawHasVersion && t->m_rawVersion >= 0x18u)
        ::renddx9abi::engineFree(lodTables);
    else
        freeLodTableTree(lodTables);
}

// sub_101BB6B0 - the pre-0x18 layer records are separate blocks built by buildLodTableTree,
// linked through +0x180..+0x18C: the four children's subtrees when the first
// link is set (only it is tested; each recursion tests its own argument), then the record.
void QuadPatchDetailLayer::freeLodTableTree(unsigned char* table)
{
    if (!table)
        return;
    unsigned char* const* const children = reinterpret_cast<TerrainLodRecord*>(table)->children;   // +0x180
    if (children[0])
    {
        freeLodTableTree(children[0]);
        freeLodTableTree(children[1]);
        freeLodTableTree(children[2]);
        freeLodTableTree(children[3]);
    }
    ::renddx9abi::engineFree(table);
}


// QuadPatch

// PE 0x1018A0E0
QuadPatch::QuadPatch(Terrain* owner)
{
    terrain = owner;
    center.x = 0.0f; center.y = 0.0f; center.z = 0.0f;
    vertexBuffer24 = 0;
    unresolved28 = 0;
    legacyVertexTable = 0;
    lastDrawnFrame = 0; lastPreloadedFrame = 0;
    lowDetailmap = 0;
    colormap = 0;
    lightmap = 0;
    heightVertexBuffer = 0;
    normalVertexBuffer = 0;
    vertexBuffer = 0;
    gridX = 0; gridZ = 0; worldX = 0; worldZ = 0; scaledX = 0; scaledZ = 0;
    worldXf = 0.0f; zero8C = 0.0f; worldZf = 0.0f; zero94 = 0.0f;
    maxHeight = 0.0f; minHeight = 0.0f;                                           // integer 0 stores (0x1018A150..)
    sphereCentre.x = 0.0f; sphereCentre.y = 0.0f; sphereCentre.z = 0.0f;
    sphereRadius = 0.0f;
    for (int i = 0; i < 4; ++i) unresolvedB4[i] = 0;
    for (int i = 0; i < 14; ++i) lightRecord[i] = 0.0f;                          // [14] stays untouched, as shipped
    lightRecord[15] = 1.0f;
    lightRecord[16] = 1.0f;
    hasNoDetailLayers = 0;
    unresolved110 = 0;
    unresolved114 = -1;
    detailMap[0] = 0; detailMap[1] = 0;
}

// Releases detail layers, textures, vertex buffers, adapter state, then the layer vector.
// The legacy vertex table was freed during load and must not be freed again.
// PE 0x1018A220
QuadPatch::~QuadPatch()
{
    for (std::vector<QuadPatchDetailLayer*>::iterator it = detailLayers.begin();
         it != detailLayers.end(); ++it)
    {
        QuadPatchDetailLayer* const layer = *it;
        if (layer)
        {
            layer->~QuadPatchDetailLayer();
            ::renddx9abi::engineFree(layer);
        }
    }

    terrainReleaseTexture(colormap);                                              // +0x4C
    terrainReleaseTexture(lightmap);                                              // +0x50
    for (int k = 0; k < 2; ++k)
        terrainReleaseTexture(detailMap[k]);                                      // +0x40, +0x44
    terrainReleaseTexture(lowDetailmap);                                          // +0x48

    if (heightVertexBuffer) dx9rend::vertexBufferRelease(heightVertexBuffer);     // +0x54
    if (vertexBuffer24)     dx9rend::vertexBufferRelease(vertexBuffer24);         // +0x24
    if (normalVertexBuffer) dx9rend::vertexBufferRelease(normalVertexBuffer);     // +0x5C
    ::rendvk::terrain::release(m_gpuGeometry);                                    // in place of +0x60

    raQuadPatchAdapterServerDestroy();
    // detailLayers' own destructor frees the vector after this body.
}

// the patch's file record: six header fields, the placement, the vertex buffer, the
// detail layers, the per-patch textures.
// PE 0x1018A5B0.
void QuadPatch::load(TerrainRawReader& reader)
{
    reader.readU32(&gridX);
    reader.readU32(&gridZ);
    reader.readU32(&maxHeight);
    reader.readU32(&minHeight);
    reader.readVec3(&sphereCentre);
    reader.readU32(&sphereRadius);

    Terrain* const t = terrain;
    const int size = t->m_patchSize;
    worldX = gridX * size;
    worldZ = gridZ * size;
    const float scaleX = t->m_primaryWorldScale.x;
    const float scaleZ = t->m_primaryWorldScale.z;
    scaledX = static_cast<int>(static_cast<double>(worldX) * scaleX);
    scaledZ = static_cast<int>(static_cast<double>(worldZ) * scaleZ);
    zero8C = 0.0f;
    zero94 = 0.0f;
    worldXf = static_cast<float>(static_cast<double>(worldX) * scaleX);
    worldZf = static_cast<float>(static_cast<double>(worldZ) * scaleZ);
    scaledXEnd = static_cast<int>(static_cast<double>(size) * scaleX) + scaledX;
    scaledZEnd = static_cast<int>(static_cast<double>(size) * scaleZ) + scaledZ;

    // 0x1018A6ED: `lea ecx, [esi+88h]; call sub_100E11B0` - the centre starts as the world origin
    // (worldXf, 0, worldZf) and moves half a patch in x and z.
    const Vec3* const origin = terrainOriginScratch(*reinterpret_cast<const Vec3*>(&worldXf));
    center.y = origin->y;
    center.x = origin->x;
    center.z = origin->z;
    center.x = static_cast<float>(static_cast<double>(size) * scaleX * 0.5 + center.x);
    center.z = static_cast<float>(static_cast<double>(size) * scaleZ * 0.5 + center.z);

    const int vertexCount = (size + 1) * (size + 1);
    std::vector<unsigned char> vertexBytes;   // what the D3D9 body writes into its vertex buffer
    unsigned int stride = 0;
    if (t->m_rawHasVersion && t->m_rawVersion >= 0x18u)
    {
        if (t->m_compactVertices)
        {
            stride = 20u;
            vertexBytes.resize(20u * static_cast<unsigned int>(vertexCount));
            void* const bits = vertexBytes.data();
            if (bits)
                reader.read(bits, static_cast<unsigned int>(20 * vertexCount));
        }
        else
        {
            stride = 24u;
            vertexBytes.resize(24u * static_cast<unsigned int>(vertexCount));
            unsigned char* bits = vertexBytes.data();
            if (bits)
                reader.read(bits, static_cast<unsigned int>(24 * vertexCount));
            if (!t->m_rawHasVersion || t->m_rawVersion < 0x1Au)
            {
                // 0x18/0x19 content: clear the border-code byte and the pad of every vertex.
                if (bits)
                {
                    for (int i = 0; i < vertexCount; ++i)
                    {
                        bits[3] = 0;
                        bits[0] = 0;
                        bits += 24;
                    }
                }
            }
        }
    }
    else
    {
        // The pre-0x18 arm: the height samples pair with the terrain's legacy base grid, two
        // discarded vec4s, then per-vertex 16-byte records and a normal table packed by
        // sub_10049E80. 1.50 content never comes here.
        stride = 24u;
        vertexBytes.resize(24u * static_cast<unsigned int>(vertexCount));
        unsigned char* const bits = vertexBytes.data();
        legacyVertexTable = ::renddx9abi::engineAlloc(static_cast<unsigned int>(4 * vertexCount));
        reader.read(legacyVertexTable, static_cast<unsigned int>(4 * vertexCount));
        if (bits)
        {
            unsigned int* v = reinterpret_cast<unsigned int*>(bits);
            for (int i = 0; i < vertexCount; ++i)
            {
                v[0] = static_cast<const unsigned int*>(t->m_legacyBaseGridTable)[i];
                v[1] = static_cast<const unsigned int*>(legacyVertexTable)[i];
                v += 6;
            }
        }
        float scratch[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        reader.readVec4(scratch);
        reader.readVec4(scratch);
        const int count2 = (t->m_patchSize + 1) * (t->m_patchSize + 1);
        if (bits)
        {
            float* v = reinterpret_cast<float*>(bits + 16);
            for (int i = 0; i < count2; ++i)
            {
                float in[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                reader.read(in, 16);
                v[0]  = in[2];
                v[-2] = in[0];
                v[-1] = in[1];
                v += 6;
            }
        }
        const int count3 = (t->m_patchSize + 1) * (t->m_patchSize + 1);
        void* const storage = ::renddx9abi::engineAlloc(static_cast<unsigned int>(12 * count3));
        float* normals = 0;
        if (storage)
        {
            normals = static_cast<float*>(storage);
            for (int i = 0; i < count3; ++i)
            {
                normals[3 * i] = 0.0f; normals[3 * i + 1] = 0.0f; normals[3 * i + 2] = 0.0f;
            }
        }
        const int side = t->m_patchSize + 1;
        reader.read(normals, static_cast<unsigned int>(12 * side * side));
        if (bits)
        {
            unsigned int* out = reinterpret_cast<unsigned int*>(bits + 20);
            const float* normal = normals;
            for (int i = 0; i < (t->m_patchSize + 1) * (t->m_patchSize + 1); ++i)
            {
                *out = packVertexNormalColor(normal);
                normal += 3;
                out += 6;
            }
        }
        ::renddx9abi::engineFree(normals);
    }
    // Compact vertices are read past and not loaded: no vanilla level is compact (decision 12;
    // Terrain::loadLodTablesAndBaseGrid logs it), so the patch draws nothing.
    if (!t->m_compactVertices)
    {
        m_gpuGeometry.vertices =
            ::rendvk::terrain::upload(vertexBytes.data(), vertexBytes.size(), "QuadPatch_SingleCompact");
        m_gpuGeometry.stride = stride;
    }
    fileEndOffset = reader.tell();
    loadDetailLayers(reader);

    // "%02ix%02i" of the grid position re-based on the centre patch, and the patch index.
    const int half = t->m_patchCount / 2;
    const int nameX = half + gridX;
    const int nameZ = half + gridZ;
    std::string name;
    name = formatString("%02ix%02i", nameX, nameZ);
    patchIndex = nameX + nameZ * t->m_patchCount;

    if (!hasNoDetailLayers)
    {
        const int savedClass = dx9rend::textureManagerSwapDefaultMipClass(2);
        {
            std::string colormapName(t->m_colormapBaseName.c_str());
            colormapName += name;
            colormap = dx9rend::textureManagerGetTexture(colormapName);
        }
        if (!t->m_lowQuality)
            loadDetailMaps();
        dx9rend::textureManagerSwapDefaultMipClass(4);                            // the answer is discarded
        std::string lowName(t->m_lowDetailmapBaseName.c_str());
        lowName += name;
        {
            std::string dds(lowName.c_str());
            dds += ".dds";
            if (::dice::hfe::fileManager->fileExists(::renddx9abi::makeHostString(dds)))
                lowDetailmap = dx9rend::textureManagerGetTexture(lowName);
        }
        dx9rend::textureManagerSwapDefaultMipClass(savedClass);
    }
    const int savedClass7 = dx9rend::textureManagerSwapDefaultMipClass(7);
    {
        std::string lightmapName(t->m_lightmapBaseName.c_str());
        lightmapName += name;
        lightmap = dx9rend::textureManagerGetTexture(lightmapName);
    }
    dx9rend::textureManagerSwapDefaultMipClass(savedClass7);
}
