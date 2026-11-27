// rend-rewrite M2.9: the Vulkan SurroundingPatch constructor, destructor and load. Included by
// Code/BF2/Geom/SurroundingPatch.cpp in place of Geom/SurroundingPatchLoad.inc; not a translation
// unit of its own.
//
// The D3D9 bodies with their buffers replaced: the patch's heights (the file's 4-byte xz records,
// a float the ring draw reads as its second position) and its normals, converted as the D3D9 body
// converts them (halves or floats), are the bytes the D3D9 body writes into its two vertex buffers,
// laid out one after the other in one pool range (m_gpuGeometry, Terrain/Terrain.h). The
// destructor gives the range back; xzVertexBuffer and heightVertexBuffer stay null. Design:
// docs/rend-rewrite/ (M2.9).

// PE 0x1018E7D0
SurroundingPatch::SurroundingPatch(Terrain* owner)
{
    terrain = owner;
    xzBytes = 0;
    lowDetailmap = 0;
    colormap = 0;
    xzVertexBuffer = 0;
    heightVertexBuffer = 0;
    originX = 0;
    originZ = 0;
    center.x = 0.0f; center.y = 0.0f; center.z = 0.0f;
    originXf = 0.0f; zero5C = 0.0f; originZf = 0.0f; zero64 = 0.0f;
    fileMaxY = 0.0f;
    fileMinY = 0.0f;
    boundsCenter.x = 0.0f; boundsCenter.y = 0.0f; boundsCenter.z = 0.0f;
    boundsRadius = 0.0f;
    slot = 0;
    for (int i = 0; i < 16; ++i) placement[i] = 0.0f;
    placement[15] = 1.0f; placement[10] = 1.0f; placement[5] = 1.0f; placement[0] = 1.0f;
    bounds.min.x = 0.0f; bounds.min.y = 0.0f; bounds.min.z = 0.0f;
    bounds.max.x = 0.0f; bounds.max.y = 0.0f; bounds.max.z = 0.0f;
    bounds.cornerLength = 0.0f; bounds.radius = 0.0f;
    bounds.dirty = 1;
    bounds.extent.x = 0.0f; bounds.extent.y = 0.0f; bounds.extent.z = 0.0f;
    bounds.centre.x = 0.0f; bounds.centre.y = 0.0f; bounds.centre.z = 0.0f;
    for (int i = 0; i < 24; ++i) corners[i] = 0.0f;
}

// Releases colormap, low-detail map, then both vertex buffers without clearing their pointers.
// The load path already freed xzBytes; do not free the dangling pointer again.
// PE 0x1018E910
SurroundingPatch::~SurroundingPatch()
{
    terrainReleaseTexture(colormap);                                              // +0x18
    terrainReleaseTexture(lowDetailmap);                                          // +0x14
    ::rendvk::terrain::release(m_gpuGeometry);
}

// PE 0x1018EFB0
// four file fields, the placement, then the packed xz bytes and the height vectors
// into two vertex buffers, and the two per-slot textures.
void SurroundingPatch::load(int slotIndex, TerrainRawReader& reader)
{
    slot = slotIndex;
    reader.readU32(&fileMaxY);
    reader.readU32(&fileMinY);
    reader.readVec3(&boundsCenter);
    reader.readU32(&boundsRadius);
    setupPlacement();

    Terrain* const t = terrain;
    // +0xFC + 4 * isCorner: the side grid's vertex count for a side slot, the corner grid's for a
    // corner slot.
    const unsigned int vertexCount = isCorner ? t->m_cornerVertexCount : t->m_sideVertexCount;
    const unsigned int xzBytesSize = 4u * vertexCount;
    xzBytes = ::renddx9abi::engineAlloc(xzBytesSize);
    reader.read(xzBytes, xzBytesSize);

    // One block: the xz records' bytes, then the normals 16-byte aligned.
    const unsigned int normalStride = t->m_halfFloatSurrounding ? 8u : 12u;
    const unsigned int normalOffset = (xzBytesSize + 15u) & ~15u;
    std::vector<unsigned char> block(normalOffset + normalStride * vertexCount);
    ::memcpy(block.data(), xzBytes, xzBytesSize);
    unsigned char* dst = block.data() + normalOffset;
    const unsigned int heightBytes = 12u * vertexCount;
    void* const storage = ::renddx9abi::engineAlloc(heightBytes);
    float* heights = 0;
    if (storage)
    {
        heights = static_cast<float*>(storage);
        for (unsigned int i = 0; i < vertexCount; ++i)
        {
            heights[3 * i] = 0.0f; heights[3 * i + 1] = 0.0f; heights[3 * i + 2] = 0.0f;
        }
    }
    reader.read(heights, heightBytes);
    if (t->m_halfFloatSurrounding)
    {
        // Four halves per vertex: x, y, z and a zero.
        const float* src = heights;
        for (unsigned int i = 0; i < vertexCount; ++i, src += 3)
        {
            float x = src[0];
            float y = src[1];
            float z = src[2];
            float w = 0.0f;
            D3DXFloat32To16Array(reinterpret_cast<D3DXFLOAT16*>(dst),     &x, 1);
            D3DXFloat32To16Array(reinterpret_cast<D3DXFLOAT16*>(dst + 2), &y, 1);
            D3DXFloat32To16Array(reinterpret_cast<D3DXFLOAT16*>(dst + 4), &z, 1);
            D3DXFloat32To16Array(reinterpret_cast<D3DXFLOAT16*>(dst + 6), &w, 1);
            dst += 8;
        }
    }
    else
    {
        // Three floats per vertex, copied (the shipped loop is unrolled by four).
        const float* src = heights;
        float* out = reinterpret_cast<float*>(dst);
        for (unsigned int i = 0; i < vertexCount; ++i, src += 3, out += 3)
        {
            out[0] = src[0];
            out[1] = src[1];
            out[2] = src[2];
        }
    }
    ::renddx9abi::engineFree(heights);
    m_gpuGeometry.vertices = ::rendvk::terrain::upload(block.data(), block.size(), "SurroundingPatch");
    m_gpuGeometry.normalOffset = normalOffset;
    m_gpuGeometry.normalStride = normalStride;

    std::string suffix;
    suffix = formatString("_s%i", slot);
    {
        std::string name(t->m_colormapBaseName.c_str());
        name += suffix;
        colormap = dx9rend::textureManagerGetTexture(name);
    }
    {
        std::string name(t->m_lowDetailmapBaseName.c_str());
        name += suffix;
        lowDetailmap = dx9rend::textureManagerGetTexture(name);
    }
}
