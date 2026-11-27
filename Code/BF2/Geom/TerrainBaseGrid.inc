// Terrain::loadLodTablesAndBaseGrid: the LOD tables, the LOD index buffer and the base grid's
// vertex buffer, created and filled from the terrain file. Included by Terrain.cpp in place; not a
// translation unit of its own. The Vulkan flavour includes Code/RendVk/Terrain/TerrainBaseGrid.inc
// instead (docs/rend-rewrite/, M2.9).

// the LOD tables, the LOD index buffer and the base grid.
// PE 0x100DA9C0
void Terrain::loadLodTablesAndBaseGrid(TerrainRawReader& reader)
{
    if (m_rawHasVersion && m_rawVersion >= 0x1Au)
    {
        // 85 records (34000 bytes in retail). The first 21 link to four children each (records
        // 1+4i..4+4i) and read their three 64-byte rows as u32 pairs in the shipped interleaving;
        // records 21..84 are read as plain (row, row+192) pairs. The links are stored as pointers
        // (TerrainLodRecord::children, retail table[96..99]).
        m_lodTables = static_cast<unsigned char*>(::renddx9abi::engineAlloc(85 * kTerrainLodRecordSize));
        int record = 0;
        int offset = 0;
        for (int child = kTerrainLodRecordSize; child < 85 * kTerrainLodRecordSize;
             child += 4 * kTerrainLodRecordSize)
        {
            unsigned int* const table = reinterpret_cast<unsigned int*>(m_lodTables + offset);
            ::memset(table, 0, sizeof(TerrainLodRecord));
            if (record < 21)
            {
                reinterpret_cast<TerrainLodRecord*>(table)->children[0] = m_lodTables + child;
                reinterpret_cast<TerrainLodRecord*>(table)->children[1] =
                    m_lodTables + child + kTerrainLodRecordSize;
                reinterpret_cast<TerrainLodRecord*>(table)->children[2] =
                    m_lodTables + child + 2 * kTerrainLodRecordSize;
                reinterpret_cast<TerrainLodRecord*>(table)->children[3] =
                    m_lodTables + child + 3 * kTerrainLodRecordSize;
            }
            unsigned int* row = table + 1;
            for (int r = 0; r < 3; ++r)
            {
                reader.readU32(row - 1);
                reader.readU32(row + 47);
                if (r)
                {
                    reader.readU32(row);      reader.readU32(row + 48);
                    reader.readU32(row + 1);  reader.readU32(row + 49);
                    reader.readU32(row + 3);  reader.readU32(row + 51);
                    reader.readU32(row + 7);  reader.readU32(row + 55);
                    reader.readU32(row + 4);  reader.readU32(row + 52);
                    reader.readU32(row + 8);  reader.readU32(row + 56);
                    reader.readU32(row + 5);  reader.readU32(row + 53);
                    reader.readU32(row + 9);  reader.readU32(row + 57);
                }
                row += 16;
            }
            ++record;
            offset += kTerrainLodRecordSize;
        }
        if (record < 85)
        {
            for (int o = kTerrainLodRecordSize * record; o < 85 * kTerrainLodRecordSize;
                 o += kTerrainLodRecordSize)
            {
                unsigned char* const table = m_lodTables + o;
                ::memset(table, 0, sizeof(TerrainLodRecord));
                unsigned char* row = table;
                for (int r = 0; r < 3; ++r)
                {
                    reader.readU32(row);
                    reader.readU32(row + 192);
                    row += 64;
                }
            }
        }
    }
    else
    {
        // The 0x18/0x19 arm reads three triples straight into +0x104.. / +0x11C.. / +0x110..: per
        // LOD the range start, its triangle count, its index count.
        for (int i = 0; i < 3; ++i)
        {
            reader.readU32(&m_lodRangeStart[i]);
            reader.readU32(&m_lodRangeTriangleCount[i]);
            reader.readU32(&m_lodRangeIndexCount[i]);
        }
    }

    reader.readU32(&m_lodIndexCount);
    m_lodIndexBuffer = dx9rend::bufferManagerCreateIndexBuffer(m_lodIndexCount, 8u, 101u);   // writeonly, INDEX16
    void* const indices = dx9rend::indexBufferLock(m_lodIndexBuffer, 0, 0, 0);
    if (indices)
        reader.read(indices, 2u * m_lodIndexCount);
    dx9rend::indexBufferUnlock(m_lodIndexBuffer);

    if (m_rawHasVersion && m_rawVersion >= 0x19u)
        reader.readByte(&m_compactVertices);

    const D3DVERTEXELEMENT9* declaration;
    if (m_compactVertices)
    {
        // "Terrain_BaseGrid": (patchSize+1)^2 four-byte vertices - x and z as bytes, a border
        // code in byte 0 (row or column position mod 4, 3 folded to 1; 0 inside), byte 3 clear.
        const int n = m_patchSize;
        m_baseGridVertexBuffer = dx9rend::bufferManagerCreateVertexBuffer(
            static_cast<unsigned int>((n + 1) * (n + 1)), 4u, 8u, "Terrain_BaseGrid");
        unsigned char* const grid = static_cast<unsigned char*>(
            dx9rend::vertexBufferLock(m_baseGridVertexBuffer, 0, 0, 0));
        if (grid)
        {
            for (int row = 0; row < m_patchSize + 1; ++row)
            {
                for (int col = 0; col < m_patchSize + 1; ++col)
                {
                    unsigned char* const v = grid + 4 * (col + row * (m_patchSize + 1));
                    v[2] = static_cast<unsigned char>(col);
                    v[1] = static_cast<unsigned char>(row);
                    if (col == 0 || col == m_patchSize)
                    {
                        v[0] = static_cast<unsigned char>(row % 4);
                        if (v[0] == 3) v[0] = 1;
                    }
                    else if (row == 0 || row == m_patchSize)
                    {
                        v[0] = static_cast<unsigned char>(col % 4);
                        if (v[0] == 3) v[0] = 1;
                    }
                    else
                        v[0] = 0;
                    v[3] = 0;
                }
            }
        }
        dx9rend::vertexBufferUnlock(m_baseGridVertexBuffer);
        declaration = kDeclPatchCompact;
    }
    else
    {
        declaration = kDeclPatchSingle;
    }
    m_vertexDeclaration = dx9rend::vertexDeclarationCreate(declaration);
}
