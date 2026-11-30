// Compiled road instances with per-chunk visibility and renderer submission.
// Distance arithmetic retains float association and unordered-comparison behavior.


#ifdef BF2_IMAGE_RENDDX9
#if !defined(_MSC_VER)
// [CHOSEN, not recovered] Compiler-typed native table entries.
#include "../../RendDX9Abi/NativeVtable.h"
#include "IRoadEditable.h"
#include <cstring>
#endif

#include "../../RendDX9Abi/ThunkAbi.h"
#include "RoadCompiled.h"
#include "RoadCompiledTemplate.h"
#include "QuadPatch.h"                    // TerrainCuller (Terrain::m_culler's type)
#include "Terrain.h"                      // terrain() - the "Terrain" singleton (dword_1024B930)
#include "../GeomMisc/Debug.h"

#include "../Math/Frustum.h"
#include "../RendDX9/RendDX9Math.h"       // the RendDX9.dll Math copies
#include "../Platform/X87Compat.h" // [CHOSEN, not recovered] the x87 chunk distance (updateChunkVisibility)
#include "../RendMisc/IRenderView.h"
#include "../RendDX9/RendDX9Base.h"       // rendererGetRenderView, the ABI host stream typedefs
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/HostFileAbi.h"
#include "../../RendDX9Abi/ModuleCommon.h"         // RD9_IID_IBASE
#include "../../RendDX9Abi/PluginAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"
#include <string>

#include <cmath>
#include <cstdint>
#include <new>

namespace dice {
namespace hfe {

namespace dx9rend {

extern void*  g_bufferManager;   // dword_1023B978 - BufferManager.cpp
extern IBase* g_Renderer;        // dword_1023D098 - BF2Render.cpp (the Renderer; same object as
                                 // g_rendererBase, read through the global retail names)

// BufferManager.cpp / StateManager.cpp, declared per TU as every other client does.
void* createVertexBuffer(void* bufferManager, unsigned int count, unsigned int stride,
                         const std::string& name, unsigned int usage);
void* bufferManagerCreateIndexBuffer(unsigned int count, unsigned int usage,
                                     unsigned int format);
void* vertexBufferLock(void* wrapper, unsigned int offsetVerts, unsigned int countVerts,
                       unsigned int flags);
bool  vertexBufferUnlock(void* wrapper);
void* indexBufferLock(void* wrapper, unsigned int offsetIndices, unsigned int countIndices,
                      unsigned int flags);
bool  indexBufferUnlock(void* wrapper);
void  vertexBufferBindStream(void* wrapper, unsigned int stream);
void  indexBufferBind(void* wrapper);
void  vertexBufferRelease(void* wrapper);                                    // --ref, sub_10014510, free
void  indexBufferRelease(void* wrapper);                                     // --ref, sub_10014300, free
// Named after the D3D call, NOT the shipped push order - see StateManager.cpp.
void  rendererDrawIndexedPrimitive(unsigned int primCount, unsigned int type, int baseVertex,
                                   unsigned int minIndex, unsigned int numVertices,
                                   unsigned int startIndex);

} // namespace dx9rend

namespace geom {

#include "RoadCompiledShared.inc"   // the tables, counting, bounds, visibility, queue insert, transform (shared with the Vulkan adapter)

// PE 0x1015B410. The vertex buffer (+0x44) and the index buffer (+0x48) released owner-side (each only when present),
// then the members in reverse order: the +0x170 string, the visible bits, the centres, radii, index
// counts and starts, and finally the IGeometry prefix's name string.
RoadCompiled::~RoadCompiled()
{
    if (m_vertexBuffer)
        dx9rend::vertexBufferRelease(m_vertexBuffer);
    if (m_indexBuffer)
        dx9rend::indexBufferRelease(m_indexBuffer);
}


// Loads versioned road vertices, indices and chunks; stream reads are unchecked.
// Missing files trap. Failed buffer locks skip reads and desynchronize the stream.
// Version 1.4 requires a chunk table even though the editable-road writer omits it.

// PE 0x1015B550
void RoadCompiled::loadMesh(const std::string& file)
{
    renddx9abi::HostStream* const stream = ::dice::hfe::fileManager->open(
        renddx9abi::makeHostString(file), static_cast<renddx9abi::HostFileMode>(2),
        static_cast<renddx9abi::HostFileAccess>(0), 0);                      // FileManager +0x18
    if (!stream)
    {
        __debugbreak();                                                      // retail INT3
        return;
    }

    stream->read(&m_versionMinor, 4);                                        // +0x18C and +0x18E
    if (m_versionMajor <= 1 && m_versionMinor <= 2)
    {
        ::renddx9abi::Debug(DebugTypeError,
            "C:\\dice\\Projects\\BF2Branches\\Patch_1_50\\Code\\BF2\\Geom\\RoadCompiled.cpp",
            140, std::string()) << "TBM: Old compiled road version on " << file << ". Needs to be recompiled";
    }

    stream->read(&m_origin, 12);                                             // +0x4C
    stream->read(&m_radius, 4);                                              // +0x58
    stream->read(&m_worldBounds.min, 12);                                    // +0x5C
    stream->read(&m_worldBounds.max, 12);                                    // +0x68
    refreshLocalBounds(*this);
    stream->read(&m_order, 4);                                               // +0x190
    stream->read(&m_vertexCount, 4);                                         // +0x3C

    m_vertexBuffer = dx9rend::createVertexBuffer(dx9rend::g_bufferManager, m_vertexCount, 32,
                                                 std::string("RoadCompiled"), 8);   // writeonly
    RoadCompiledVertex* const vertices = static_cast<RoadCompiledVertex*>(
        dx9rend::vertexBufferLock(m_vertexBuffer, 0, 0, 0));
    // The shipped reader reuses the completed vertex counter as its chunk-start slot.
    unsigned int start = 0;
    float alpha;
    if (vertices)
    {
        RoadCompiledVertex* out = vertices;
        for (; static_cast<int>(start) < static_cast<int>(m_vertexCount); ++start, ++out) // `jge` - signed
        {
            float position[3] = { 0.0f, 0.0f, 0.0f };
            float uv0[2]      = { 0.0f, 0.0f };
            float uv1[2]      = { 0.0f, 0.0f };
            float skipped12[3] = { 0.0f, 0.0f, 0.0f };
            float skipped16[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

            stream->read(position, 12);
            if (m_versionMajor == 1 && m_versionMinor == 2)
                stream->read(skipped12, 12);
            stream->read(uv0, 8);
            stream->read(uv1, 8);
            if (m_versionMajor == 1 && m_versionMinor == 2)
                stream->read(skipped16, 16);
            if (m_versionMajor >= 1 && m_versionMinor >= 3)
                stream->read(&alpha, 4);
            else
                alpha = 1.0f;

            out->position[0] = position[0];
            out->position[1] = position[1];
            out->position[2] = position[2];
            out->uv0[0]      = uv0[0];
            out->uv0[1]      = uv0[1];
            out->uv1[0]      = uv1[0];
            out->uv1[1]      = uv1[1];
            out->alpha       = alpha;
        }
    }
    dx9rend::vertexBufferUnlock(m_vertexBuffer);

    stream->read(&m_indexCount, 4);                                          // +0x40
    if (m_indexCount)
    {
        m_indexBuffer = dx9rend::bufferManagerCreateIndexBuffer(
            static_cast<unsigned int>(m_indexCount), 8, 101);                // writeonly, INDEX16
        void* const indices = dx9rend::indexBufferLock(m_indexBuffer, 0, 0, 0);
        if (indices)
            stream->read(indices, 2u * static_cast<unsigned int>(m_indexCount));
        dx9rend::indexBufferUnlock(m_indexBuffer);
    }

    if (m_versionMajor >= 1 && m_versionMinor >= 4)
    {
        stream->read(&m_chunkCount, 4);                                      // +0x114
        // Unwritten on a first failed read; later short reads retain the preceding value.
        unsigned int indexCount;
        float radius;
        for (unsigned int i = 0; i < m_chunkCount; ++i)
        {
            Vec3         centre     = { 0.0f, 0.0f, 0.0f };
            stream->read(&start, 4);
            stream->read(&indexCount, 4);
            stream->read(&radius, 4);
            stream->read(&centre, 12);
            m_chunkStarts.push_back(start);                                  // sub_100AE870 on +0x118
            m_chunkIndexCounts.push_back(indexCount);                        // sub_100AE870 on +0x128
            m_chunkRadii.push_back(radius);                                  // sub_1004E420 on +0x138
            m_chunkCentres.push_back(centre);                                // sub_10095BB0 on +0x148
            m_chunkVisible.push_back(false);                                 // sub_1013AD50 on +0x158
        }
        m_anyChunkVisible = 0;
    }

    stream->release();                                                       // +0x08
}


// Draws visible chunk runs with the effect pass already active; older meshes draw whole.
// Binds vertices before checking indices. Chunk primitive counts use unsigned division;
// the pre-1.4 whole-buffer count uses signed division.

// PE 0x1015AFD0
void RoadCompiled::draw()
{
    if (!m_vertexCount)
        return;

    dx9rend::vertexBufferBindStream(m_vertexBuffer, 0);
    if (!m_indexBuffer)
    {
        ::renddx9abi::Debug(DebugTypeError,
            "C:\\dice\\Projects\\BF2Branches\\Patch_1_50\\Code\\BF2\\Geom\\RoadCompiled.cpp",
            291, std::string()) << "TBM: the new roads need a idx Buffer!";
        return;
    }
    dx9rend::indexBufferBind(m_indexBuffer);

    if (m_versionMajor >= 1 && m_versionMinor >= 4)
    {
        unsigned int start = 0;          // var_8 - only ever read after a visible chunk set it
        unsigned int count = 0;          // ebx
        unsigned int i     = 0;          // esi
        if (m_chunkCount)
        {
            do
            {
                if (m_chunkVisible[i])
                {
                    start = m_chunkStarts[i];
                    count = m_chunkIndexCounts[i];
                    ++i;
                    while (i < m_chunkCount)
                    {
                        if (!m_chunkVisible[i])
                        {
                            dx9rend::rendererDrawIndexedPrimitive(count / 3u, 4u, 0, 0u,
                                                                  m_vertexCount, start);
                            count = 0;
                            break;
                        }
                        count += m_chunkIndexCounts[i];
                        ++i;
                    }
                }
                ++i;
            }
            while (i < m_chunkCount);

            if (count)
                dx9rend::rendererDrawIndexedPrimitive(count / 3u, 4u, 0, 0u, m_vertexCount, start);
        }
    }
    else
    {
        dx9rend::rendererDrawIndexedPrimitive(static_cast<unsigned int>(m_indexCount / 3), 4u, 0, 0u,
                                              m_vertexCount, 0u);
    }
}

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
