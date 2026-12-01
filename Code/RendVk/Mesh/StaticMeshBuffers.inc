// rend-rewrite M2.6: StaticMeshTemplate::buildVertexBuffers and buildIndexBuffer in the Vulkan
// build. Included by Code/BF2/Geom/StaticMeshMaterial.cpp in place of Geom/StaticMeshBuffers.inc,
// so it sees the unit's helpers and declarations. Not a translation unit of its own.
//
// This is the D3D9 file with only its buffers replaced: everything the D3D9 bodies compute stays
// as it is - the declaration's classification, the compression scales, the vegetation normals and
// copies, the packing, the vegetation index copies, the declaration released and the source data
// freed - so the template's CPU fields come out the same. Where the D3D9 bodies create and lock
// buffers, the streams are laid out in one block of memory, packed there and uploaded into a pool
// range, and the indices into a range of their own (Mesh/Mesh.h, the template's m_gpuGeometry).
// The template creates no D3D9 buffer: m_vertexStream, m_uvStreams, m_tangentStream and
// m_indexBuffer stay null. A stream's bytes on the GPU are the bytes the D3D9 body writes into its
// buffer, except the tangent stream (M3.5): it holds the first tangent with its handedness, as
// short4n, w the sign s for which s * cross(normal, tangent) is the bitangent (Mesh/Mesh.h). The
// file gives the handedness in byte 26 of each source vertex (the low byte of the third word after
// the normal, which the D3D9 body writes into the position's w): retail's shader builds the
// binormal as cross(tangent, normal) * (1 - 2 w), so s = 2 w - 1. Retail reads w from the
// compressed position only, and an uncompressed vertex always as 1; here it is read from the file
// for both. The vertex declaration is still the one MeshTemplate::readGeometry makes (a stand-in
// declaration), read and released here as in the D3D9 body. Since M3.8 the file's positions are
// kept for buildIndexBuffer, which generates the levels of detail from them.

// buildVertexBuffers - 0x10117410, 3421 bytes: the largest body in this file.

namespace {

// sub_10049F20 - the 10:10:10 packed normal.
unsigned int packNormal10(const float* n)
{
    return (static_cast<int>(n[0] * 511.0f) & 0x3FF)
         | ((((static_cast<int>(n[1] * 511.0f) & 0x3FF)
              | ((static_cast<int>(n[2] * 511.0f) & 0x3FF) << 10)) << 10));
}

// PE 0x10049E80 - the D3DCOLOR packed normal, truncating y, z, then x.
unsigned int packNormalColor(const float* n)
{
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    const unsigned int y = 127u - static_cast<unsigned int>(bf2x87::integer<int>(
        bf2x87::mul(bf2x87::wide(n[1]), bf2x87::wide(-127.0f))));
    const unsigned int z = 127u - static_cast<unsigned int>(bf2x87::integer<int>(
        bf2x87::mul(bf2x87::wide(n[2]), bf2x87::wide(-127.0f))));
    const unsigned int x = 127u - static_cast<unsigned int>(bf2x87::integer<int>(
        bf2x87::mul(bf2x87::wide(n[0]), bf2x87::wide(-127.0f))));
#else
    const unsigned int y = static_cast<unsigned int>(127 - static_cast<int>(n[1] * -127.0f));
    const unsigned int z = static_cast<unsigned int>(127 - static_cast<int>(n[2] * -127.0f));
    const unsigned int x = static_cast<unsigned int>(127 - static_cast<int>(n[0] * -127.0f));
#endif
    return (x << 16) | ((y & 0xFF) << 8) | (z & 0xFF) | 0xFF000000u;
}

// Packs a normal as DEC3N when the device supports that declaration type, else as D3DCOLOR.
// PE 0x10049FB0 (DeviceCaps query 14 through sub_100013A0, then a tail jump to either encoder).
unsigned int packNormal(const float* n)
{
    return ::dice::hfe::dx9rend::deviceCapsSupportsDeclType(14u) ? packNormal10(n)
                                                                 : packNormalColor(n);
}

inline float maxAbs(float a, float b)
{
    const float fa = static_cast<float>(::fabs(static_cast<double>(a)));
    const float fb = static_cast<float>(::fabs(static_cast<double>(b)));
    return fa >= fb ? fa : fb;
}

const float kMinCompressExtent = 0.00000011920929f;

// rend-rewrite M3.5: the native tangent (see the file comment): x, y, z of the file's tangent and
// the sign from the vertex's flip byte, as short4n.
void packTangent(const float* t, unsigned char flip, char* out)
{
    short* const s = reinterpret_cast<short*>(out);
    for (int i = 0; i < 3; ++i)
    {
        float v = t[i];
        v = v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
        s[i] = static_cast<short>(::floor(v * 32767.0f + 0.5f));
    }
    s[3] = flip ? 32767 : -32767;
}

} // anonymous namespace

// PE 0x10117410: slot +0xC8.
void StaticMeshTemplate::buildVertexBuffers()
{
    // the declaration wrapper's D3D object (retail wrapper +0x08), and GetDeclaration is
    // slot +0x10 of IDirect3DVertexDeclaration9.
    D3DVERTEXELEMENT9 elements[256];
    {
        IDirect3DVertexDeclaration9* const decl =
            ::dice::hfe::dx9rend::vertexDeclarationD3D(m_vertexDeclaration);
        decl->GetDeclaration(elements, &m_declElementCount);
    }

    const bool compress = this->getCompressVertexData();
    const int  maxRepeat = this->getMaxTextureRepeat();
    const float uvScale = 32767.0f / static_cast<float>(maxRepeat);

    if (compress)
    {
        float z = maxAbs(m_bounds.max.z, m_bounds.min.z);
        float y = maxAbs(m_bounds.max.y, m_bounds.min.y);
        float x = maxAbs(m_bounds.max.x, m_bounds.min.x);
        if (z < kMinCompressExtent) z = kMinCompressExtent;
        if (y < kMinCompressExtent) y = kMinCompressExtent;
        if (x < kMinCompressExtent) x = kMinCompressExtent;

        // sub_1007B220 returns the lazily-built shared Vec3(1,1,1) at dword_10247BFC.
        m_compressScale.z = (1.0f / z) * 32767.0f;
        m_compressScale.x = (1.0f / x) * 32767.0f;
        m_compressScale.y = (1.0f / y) * 32767.0f;

        m_decompressScale.x = 1.0f / m_compressScale.x;
        m_decompressScale.z = 1.0f / m_compressScale.z;
        m_decompressScale.y = 1.0f / m_compressScale.y;
        m_uvDecompress = 1.0f / uvScale;
    }
    else
    {
        m_compressScale.x = 1.0f; m_compressScale.y = 1.0f; m_compressScale.z = 1.0f;
        m_decompressScale.x = 1.0f; m_decompressScale.y = 1.0f; m_decompressScale.z = 1.0f;
        m_uvDecompress = 1.0f;
    }

    // classify the declaration's elements from index 3 on
    // The source vertex begins with position (12 B), normal (12 B) and four unread bytes; the first
    // texcoord therefore lands at byte 28, which is what the cursor starts at.
    // Both lists are bounded by the element array, so they cannot overflow where the shipped
    // vectors would merely grow.
    unsigned int texcoordOffsets[256];
    unsigned int texcoordCount = 0;
    unsigned int tangentOffsets[256];
    unsigned int tangentCount = 0;
    {
        unsigned int cursor = 28;
        for (unsigned int i = 3; i < m_declElementCount; ++i)
        {
            switch (elements[i].Usage)
            {
            case D3DDECLUSAGE_TEXCOORD:                  // 5
                texcoordOffsets[texcoordCount++] = cursor;
                cursor += 8;
                break;
            case D3DDECLUSAGE_TANGENT:                   // 6
                tangentOffsets[tangentCount++] = cursor;
                cursor += 12;
                break;
            case D3DDECLUSAGE_BINORMAL:                  // 7
                // sub_100E22D0 pushes onto the tangent list as well. Unlike the tangent case the
                // shipped body does not advance the cursor here.
                tangentOffsets[tangentCount++] = cursor;
                break;
            default:
                break;
            }
        }
    }

    m_extraUvCount      = static_cast<int>(texcoordCount) - 1;
    m_hasTwoTangentSets = static_cast<unsigned char>(tangentCount == 2);

    const unsigned int stream0Stride = compress ? 16u : 32u;

    // lay out the streams the D3D9 body creates, one after another in one range
    namespace vkm = ::rendvk::mesh;
    namespace gfx = ::rendvk::gfx;
    vkm::Geometry& gpu = m_gpuGeometry;
    vkm::release(gpu);   // a template loads once; anything held is from an earlier load
    // packNormal's choice
    const gfx::VertexElement packedNormal =
        ::dice::hfe::dx9rend::deviceCapsSupportsDeclType(14u) ? gfx::VertexElement::dec3n
                                                              : gfx::VertexElement::colour;
    const gfx::VertexElement uvType = compress ? gfx::VertexElement::short2 : gfx::VertexElement::float2;
    uint64_t vertexBytes = 0;
    vkm::Stream& base = gpu.streams[vkm::staticBase];
    vkm::place(base, vertexBytes, m_vertexCount, stream0Stride);
    if (compress)
    {
        base.add(vkm::Usage::position, 0, gfx::VertexElement::short4, 0);
        base.add(vkm::Usage::normal, 0, packedNormal, 8);
        base.add(vkm::Usage::texcoord, 0, gfx::VertexElement::short2, 12);
    }
    else
    {
        base.add(vkm::Usage::position, 0, gfx::VertexElement::float3, 0);
        base.add(vkm::Usage::normal, 0, gfx::VertexElement::float3, 12);
        base.add(vkm::Usage::texcoord, 0, gfx::VertexElement::float2, 24);
    }

    // The three gating masks, in the shipped order {4, 8, 16}: an extra uv set beyond the first
    // three is always created, the first three only when the template's used-flag set matches its
    // whole-flag set under that bit.
    {
        static const unsigned int kUvGateMasks[3] = { 4u, 8u, 16u };
        // Bounded by the five streams the template holds, which the D3D9 loop is not.
        for (unsigned int i = 0; i < texcoordCount - 1u && i < 5u; ++i)
        {
            unsigned int gated = texcoordCount - 2u;
            if (gated > 3u)
                gated = 3u;
            if (i >= gated ||
                (kUvGateMasks[i] & m_shaderFlagsAll) == (kUvGateMasks[i] & m_shaderFlagsUsed))
            {
                vkm::Stream& uv = gpu.streams[vkm::staticUv0 + i];
                vkm::place(uv, vertexBytes, m_vertexCount, compress ? 4u : 8u);
                uv.add(vkm::Usage::texcoord, static_cast<uint8_t>(i + 1), uvType, 0);
            }
        }
    }

    // A template without tangents gets a tangent stream of no bytes, which D3D9 refuses to create;
    // the D3D9 body then locks nothing and fills no stream. Here it is left without geometry. The
    // stream holds the native tangent (packTangent); a second tangent set, which retail's shader
    // does not read and no vanilla mesh has, is left out.
    vkm::Stream& tangent = gpu.streams[vkm::staticTangent];
    vkm::place(tangent, vertexBytes, m_vertexCount, tangentCount ? 8u : 0u);
    if (tangentCount)
        tangent.add(vkm::Usage::tangent, 0, gfx::VertexElement::short4n, 0);
    // rend-rewrite M5.5: a vegetation template's wind weights, filled by the import after packing.
    vkm::Stream& foliage = gpu.streams[vkm::staticFoliage];
    vkm::place(foliage, vertexBytes, m_vertexCount, m_isVegetation ? 8u : 0u);
    if (m_isVegetation)
        foliage.add(vkm::Usage::foliage, 0, gfx::VertexElement::half4, 0);
    gpu.vertexCount = m_vertexCount;
    gpu.positionScale[0] = m_decompressScale.x;
    gpu.positionScale[1] = m_decompressScale.y;
    gpu.positionScale[2] = m_decompressScale.z;
    gpu.texcoordScale = m_uvDecompress;

    // the streams' memory in place of the locks
    std::vector<char> staging(static_cast<size_t>(vertexBytes));
    char* const stream0 = base.stride ? staging.data() + base.offset : 0;
    char* const tangentStream = tangent.stride ? staging.data() + tangent.offset : 0;
    char* uvStreams[5] = { 0, 0, 0, 0, 0 };
    for (unsigned int i = 0; i < 5u; ++i)
    {
        const vkm::Stream& uv = gpu.streams[vkm::staticUv0 + i];
        if (uv.stride)
            uvStreams[i] = staging.data() + uv.offset;
    }

    if (stream0 && tangentStream)
    {
        // vegetation pass 1: per-material normal recompute around the material centroid

        // Vegetation processing visits only geometry 0.
        if (m_isVegetation)
        {
            const StaticMeshLodMaterialLists& geom0 = *m_materials.data();   // unguarded, as shipped
            const unsigned int lods = static_cast<unsigned int>(geom0.size());
            for (unsigned int l = 0; l < lods; ++l)
            {
                const StaticMeshMaterialList& materials = geom0.data()[l];
                const unsigned int count = materialCount(materials);
                for (unsigned int m = 0; m < count; ++m)
                {
                    StaticMeshMaterial* const material = materialAt(materials, m);
                    const ShaderMaterial* const shader = material->m_shaderMaterial;
                    if (shader->textures[2])
                        continue;
                    const ::dice::hfe::dx9rend::EngineTexture* const base =
                        static_cast<const ::dice::hfe::dx9rend::EngineTexture*>(shader->textures[1]);
                    if (base->name.find("tile_", 0, 5) != std::string::npos)
                        continue;

                    material->m_vegetationNonTiled = 1;
                    if (m_keepVegetationNormals)
                        continue;

                    const unsigned int vertices = material->m_vertexCount;
                    float cx = 0.0f, cy = 0.0f, cz = 0.0f;
                    if (vertices)
                    {
                        const char* cursor = static_cast<const char*>(m_vertexData)
                                           + m_vertexStride * material->m_vertexStart;
                        for (unsigned int v = 0; v < vertices; ++v, cursor += m_vertexStride)
                        {
                            const float* const p = reinterpret_cast<const float*>(cursor);
                            cx += p[0]; cy += p[1]; cz += p[2];
                        }
                        const float inverse = 1.0f / static_cast<float>(vertices);
                        cx *= inverse; cy *= inverse; cz *= inverse;

                        for (unsigned int v = 0; v < vertices; ++v)
                        {
                            float* const p = reinterpret_cast<float*>(
                                static_cast<char*>(m_vertexData)
                                + m_vertexStride * (v + material->m_vertexStart));
                            float n[3];
                            n[0] = p[0] - cx;
                            n[1] = p[1] - cy;
                            n[2] = p[2] - cz;
                            rendmath::normalize(*reinterpret_cast<Vec3*>(n));
                            p[3] = n[0];
                            p[4] = n[1];
                            p[5] = n[2];
                        }
                    }
                }
            }

            // vegetation pass 2: the 32-byte per-vertex copies into +0x1DC..+0x1E8
            // The shipped body re-tests m_isVegetation here although it is already inside the same
            // guard; kept.
            if (m_isVegetation)
            {
                const unsigned int lods2 = static_cast<unsigned int>(geom0.size());
                for (unsigned int l = 0; l < lods2; ++l)
                {
                    const StaticMeshMaterialList& materials = geom0.data()[l];
                    const unsigned int count = materialCount(materials);
                    for (unsigned int m = 0; m < count; ++m)
                    {
                        StaticMeshMaterial* const material = materialAt(materials, m);
                        const unsigned int vertices = material->m_vertexCount;
                        material->m_vegetationVertexCount = vertices;

                        char* const copy =
                            static_cast<char*>(::renddx9abi::engineAlloc(32u * vertices));
                        if (copy)
                        {
                            float* fill = reinterpret_cast<float*>(copy);
                            for (unsigned int v = 0; v < vertices; ++v, fill += 8)
                            {
                                for (int k = 0; k < 8; ++k)
                                    fill[k] = -1.0f;
                            }
                        }
                        material->m_vegetationVertices = copy;

                        for (unsigned int v = 0; v < vertices; ++v)
                        {
                            const unsigned int* const src = reinterpret_cast<const unsigned int*>(
                                static_cast<const char*>(m_vertexData)
                                + m_vertexStride * (v + material->m_vertexStart));
                            unsigned int* const dst =
                                reinterpret_cast<unsigned int*>(copy + 32u * v);
                            dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2];
                            dst[3] = src[3]; dst[4] = src[4]; dst[5] = src[5];
                            dst[6] = src[7]; dst[7] = src[8];        // the uv set at byte 28
                        }
                    }
                }
            }
        }

        // the packing loop
        // Both cursors advance every iteration regardless of which branch runs - shipped.
        char* compressedCursor   = stream0 + 6;
        char* uncompressedCursor = stream0;
        unsigned int uvCursor    = 0;      // the byte offset into every extra uv stream
        char* tangentCursor      = tangentStream;

        for (unsigned int v = 0, sourceOffset = 0; v < m_vertexCount; ++v)
        {
            const char* const source = static_cast<const char*>(m_vertexData) + sourceOffset;

            if (compress)
            {
                const float* const p = reinterpret_cast<const float*>(source);
                short* const out = reinterpret_cast<short*>(compressedCursor);
                out[-3] = static_cast<short>(static_cast<int>(p[0] * m_compressScale.x));
                out[-2] = static_cast<short>(static_cast<int>(p[1] * m_compressScale.y));
                out[-1] = static_cast<short>(static_cast<int>(p[2] * m_compressScale.z));
                out[0]  = static_cast<short>(m_isRoad
                              ? 1
                              : *reinterpret_cast<const unsigned char*>(source + 26));

                *reinterpret_cast<unsigned int*>(compressedCursor + 2) =
                    packNormal(reinterpret_cast<const float*>(source + 12));

                unsigned int sourceUv = 28;
                for (unsigned int t = 0; t < texcoordCount; ++t, sourceUv += 8)
                {
                    const float* const uv = reinterpret_cast<const float*>(source + sourceUv);
                    const short u = static_cast<short>(
                        static_cast<int>(::floor(uvScale * uv[0] + 0.5f)));
                    const short w = static_cast<short>(
                        static_cast<int>(::floor(uvScale * uv[1] + 0.5f)));
                    if (t == 0)
                    {
                        *reinterpret_cast<short*>(compressedCursor + 6) = u;
                        *reinterpret_cast<short*>(compressedCursor + 8) = w;
                    }
                    else if (uvStreams[t - 1])
                    {
                        short* const slot =
                            reinterpret_cast<short*>(uvStreams[t - 1] + uvCursor);
                        slot[0] = u;
                        slot[1] = w;
                    }
                }

                packTangent(reinterpret_cast<const float*>(source + sourceUv),
                            *reinterpret_cast<const unsigned char*>(source + 26), tangentCursor);
                tangentCursor += 8;
                uvCursor += 4;
            }
            else
            {
                const unsigned int* const src = reinterpret_cast<const unsigned int*>(source);
                unsigned int* const dst = reinterpret_cast<unsigned int*>(uncompressedCursor);
                dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2];
                dst[3] = src[3]; dst[4] = src[4]; dst[5] = src[5];

                unsigned int sourceUv = 28;
                const unsigned int* uv = src + 7;
                for (unsigned int t = 0; t < texcoordCount; ++t, sourceUv += 8, uv += 2)
                {
                    if (t == 0)
                    {
                        dst[6] = uv[0];
                        dst[7] = uv[1];
                    }
                    else if (uvStreams[t - 1])
                    {
                        unsigned int* const slot =
                            reinterpret_cast<unsigned int*>(uvStreams[t - 1] + uvCursor);
                        slot[0] = uv[0];
                        slot[1] = uv[1];
                    }
                }
                uvCursor += 8;
                packTangent(reinterpret_cast<const float*>(source + sourceUv),
                            *reinterpret_cast<const unsigned char*>(source + 26), tangentCursor);
                tangentCursor += 8;
            }

            sourceOffset       += m_vertexStride;
            compressedCursor   += 16;
            uncompressedCursor += 32;
        }

        // rend-rewrite M5.5: after vegetation pass 1, which marks the leaf materials.
        if (foliage.stride)
            ::rendvk::retail::staticWind(*this, staging.data() + foliage.offset);
        gpu.vertices = vkm::upload(staging.data(), vertexBytes, m_name.c_str());
        // rend-rewrite M5.12: a tree's thinned leaf cards are copies of its vertices, made with its
        // levels in buildIndexBuffer.
        if (m_isVegetation && gpu.vertices)
            m_import.vertexBytes.swap(staging);

        // rend-rewrite M3.8: the file's positions, which buildIndexBuffer simplifies lod 0 with
        // (Import/StaticMesh.h); the file's data is freed below.
        std::vector<float>& positions = m_import.positions;
        positions.resize(3u * m_vertexCount);
        for (unsigned int v = 0; v < m_vertexCount; ++v)
            ::memcpy(&positions[3u * v], static_cast<const char*>(m_vertexData) + m_vertexStride * v,
                        3u * sizeof(float));
    }
    if (!gpu.vertices)
    {
        if (!stream0 || !tangentStream)
            vkm::logNotLoaded(m_name.c_str(), "no tangents");   // upload failures log themselves
        vkm::release(gpu);
    }

    // m_vertexData IS freed BUT NOT nulled - only the declaration pointer is cleared. Shipped

    ::dice::hfe::dx9rend::vertexDeclarationRelease(m_vertexDeclaration);
    void* const vertexData = m_vertexData;
    m_vertexDeclaration = 0;
    ::renddx9abi::engineFree(vertexData);
}


// Copies index runs into vegetation materials in geometry 0, then builds the base buffer.
// Only primitive types 4 and 5 assign a count; other types reuse the previous value,
// including an uninitialized value for the first material. Allocations are not checked.
// PE 0x10115B30: slot +0xCC.
void StaticMeshTemplate::buildIndexBuffer()
{
    if (m_isVegetation)
    {
        const StaticMeshLodMaterialLists& geom0 = *m_materials.data();   // unguarded, as shipped
        int indexCount = 0;      // var_10: the shipped slot is NOT initialised - see the note above
        unsigned int lod = 0;
        while (lod < static_cast<unsigned int>(geom0.size()))
        {
            const StaticMeshMaterialList& materials = geom0.data()[lod];
            const unsigned int count = materialCount(materials);
            for (unsigned int i = 0; i < count; ++i)
            {
                StaticMeshMaterial* const material = materialAt(materials, i);
                if (m_primitiveType == 4)
                    indexCount = 3 * static_cast<int>(material->m_primitiveCount);
                else if (m_primitiveType == 5)
                    indexCount = static_cast<int>(material->m_primitiveCount) + 2;

                material->m_vegetationIndexCount = static_cast<unsigned int>(indexCount);
                void* const copy = ::renddx9abi::engineAlloc(2u * indexCount);
                material->m_vegetationIndices = static_cast<unsigned short*>(copy);
                ::memcpy(copy, m_indexData + material->m_indexStart, 2u * indexCount);
            }
            ++lod;
        }
    }

    // MeshTemplate::buildIndexBuffer's work, into a pool range: the indices are uploaded and the
    // source freed (and, as there, not nulled). The import records each material's range first
    // (M3.5); a template of strips uploads them rewritten as lists.
    namespace vkm = ::rendvk::mesh;
    vkm::Geometry& gpu = m_gpuGeometry;
    std::vector<uint16_t> lists;
    ::rendvk::retail::staticIndices(*this, m_indexData, m_indexCount, lists);
    const uint16_t* const indices = lists.empty() ? m_indexData : lists.data();
    const uint32_t indexCount = lists.empty() ? m_indexCount : static_cast<uint32_t>(lists.size());
    const uint64_t indexBytes = 2ull * indexCount;
    if (gpu.vertices && indexBytes)
    {
        gpu.indices = vkm::upload(indices, indexBytes, m_name.c_str());
        gpu.indexCount = gpu.indices ? indexCount : 0;
    }
    ::renddx9abi::engineFree(m_indexData);

    if (gpu.indices)
        vkm::countLoad(gpu.vertices.size, gpu.indices.size);
    ::renddx9abi::logf("StaticMesh: %s -> %u vertices (%s, %llu bytes), %u indices (%llu bytes); %s",
                       m_name.c_str(), gpu.vertexCount,
                       gpu.streams[vkm::staticBase].stride == 16u ? "compressed" : "uncompressed",
                       static_cast<unsigned long long>(gpu.vertices.size), gpu.indexCount,
                       static_cast<unsigned long long>(gpu.indices.size), vkm::totalsLine());
}
