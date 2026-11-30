// rend-rewrite M5.7: the engine adapter's compiled roads, the Vulkan build's RoadCompiled mesh. Retail
// layer (README, Rules). Design: docs/rend-rewrite/ (M5.7).
//
// The Vulkan flavour replaces Geom/RoadCompiled.cpp with this unit. The bodies both flavours build
// (the IRoad and IGeometry tables, reference counting, bounds, chunk visibility, the queue insert and
// the transform) are RoadCompiledShared.inc, included here as retail's unit includes it; the
// template, its textures and the road renderer stay retail's units. What differs is the mesh:
//
// - loadMesh reads the file as retail's does, every version, into memory instead of D3D9 buffers,
//   keeps the chunk table the shared visibility reads, and puts the vertices and indices in the
//   geometry pool;
// - each road becomes a mesh of the ground overlay (Overlay/Overlay.h, M5 decision 5): its triangles
//   cut into pieces of kPieceIndices indices with their bounds, drawn with a standard surface over
//   the template's primary texture, blended by its alpha times the vertex's edge alpha, roughness
//   0.85 (the import's class for roads). Retail's second texture, mixed in at 1 - the template's
//   blend factor (0.15 on vanilla's), is not drawn: it is another colour texture (often the primary
//   itself), which the standard surface's detail multiply would darken;
// - the frame's call (roadsRender, from the world half) places the road's writer, by its transform and
//   in retail's order (the template's priority, then the road's order), and keeps the materials up to
//   date as textures get their images.
//
// Retail's view-distance fade-off is not native: the overlay draws a road at every distance. The
// renderer's queue (RoadCompiledRenderer) is emptied by the world half unread, so draw, which only
// its walk reaches, stops.
#include "../../RendDX9Abi/ThunkAbi.h"
#if !defined(_MSC_VER)
#include "../../RendDX9Abi/NativeVtable.h"
#include "../../BF2/Geom/IRoadEditable.h"
#endif
#include "../../BF2/Geom/RoadCompiled.h"
#include "../../BF2/Geom/RoadCompiledTemplate.h"
#include "../../BF2/Geom/QuadPatch.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/GeomMisc/Debug.h"
#include "../../BF2/Math/Frustum.h"
#include "../../BF2/RendDX9/RendDX9Math.h"
#include "../../BF2/Platform/X87Compat.h"
#include "../../BF2/RendMisc/IRenderView.h"
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/Texture.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/HostFileAbi.h"
#include "../../RendDX9Abi/ModuleCommon.h"
#include "../../RendDX9Abi/PluginAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"

#include "Roads.h"
#include "../D3D9Off/Bridge.h"
#include "../Material/Standard.h"
#include "../Mesh/Mesh.h"
#include "../Overlay/Overlay.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

namespace dice {
namespace hfe {
namespace geom {

#include "../../BF2/Geom/RoadCompiledShared.inc"  // the tables, counting, bounds, visibility, queue insert, transform

namespace {

// Indices per overlay piece: runs of the road's triangles, which follow the road along its length.
constexpr uint32_t kPieceIndices = 1536;
// The import's surface class for roads (Import/StaticMesh.cpp, "road" and "tarmac").
constexpr float kRoughness = 0.85f;

namespace vk = ::rendvk;

void logf(const char* format, ...)
{
    std::fputs("[rend-vk] roads: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

// A road's native objects.
struct Native
{
    vk::gfx::PoolRange vertices;
    vk::gfx::PoolRange indices;
    std::vector<vk::overlay::Piece> pieces;
    vk::material::Instance material;
    vk::overlay::MeshId mesh;
    vk::overlay::WriterId writer;
    Mat4 placed;  // the transform the writer was added with
};

std::unordered_map<RoadCompiled*, Native>& natives()
{
    static std::unordered_map<RoadCompiled*, Native> n;
    return n;
}

uint32_t g_imagesSeen = 0;
bool g_on = true;

vk::material::standard::Desc materialDesc(const RoadCompiled& road)
{
    vk::material::standard::Desc d;
    d.name = road.m_template ? road.m_template->m_name.c_str() : "road";
    d.baseColour = road.m_template ? vk::texture::of(road.m_template->m_texture0) : vk::gfx::Texture();
    d.roughness[0] = d.roughness[1] = kRoughness;
    d.metalness = 0.0f;
    d.texcoordSet = 0;
    d.state.alpha = vk::material::AlphaMode::blended;
    return d;
}

void releaseNative(Native& n)
{
    vk::overlay::removeMesh(n.mesh);  // and its writer
    n.mesh = vk::overlay::MeshId();
    n.writer = vk::overlay::WriterId();
    vk::material::destroy(n.material);
    n.material = vk::material::Instance();
    if (vk::gfx::Device* const device = vk::bridge::device())
    {
        device->free(n.vertices);
        device->free(n.indices);
    }
    n.vertices = vk::gfx::PoolRange();
    n.indices = vk::gfx::PoolRange();
    n.pieces.clear();
}

// The overlay mesh of a loaded road: its vertices (RoadCompiledVertex) and indices in the pool, its
// triangles in pieces with their bounds.
void buildNative(RoadCompiled& road, const std::vector<RoadCompiledVertex>& vertices,
                 const std::vector<uint16_t>& indices, const std::string& file)
{
    Native& n = natives()[&road];
    releaseNative(n);
    const uint32_t usable = static_cast<uint32_t>(indices.size()) / 3u * 3u;
    if (vertices.empty() || usable == 0)
    {
        logf("%s has no triangles; not drawn", file.c_str());
        return;
    }
    n.vertices = vk::mesh::upload(vertices.data(), vertices.size() * sizeof(RoadCompiledVertex), file.c_str());
    n.indices = vk::mesh::upload(indices.data(), usable * sizeof(uint16_t), file.c_str());
    if (!n.vertices || !n.indices)
    {
        releaseNative(n);
        return;
    }
    n.material = vk::material::standard::create(materialDesc(road));
    for (uint32_t first = 0; first < usable; first += kPieceIndices)
    {
        vk::overlay::Piece piece;
        piece.firstIndex = first;
        piece.indexCount = std::min(kPieceIndices, usable - first);
        piece.material = n.material;
        float mn[3] = {1e30f, 1e30f, 1e30f};
        float mx[3] = {-1e30f, -1e30f, -1e30f};
        for (uint32_t i = first; i < first + piece.indexCount; ++i)
        {
            const uint16_t v = indices[i];
            if (v >= vertices.size())
                continue;  // drawn as the GPU reads it; outside the bounds
            for (int a = 0; a < 3; ++a)
            {
                mn[a] = std::min(mn[a], vertices[v].position[a]);
                mx[a] = std::max(mx[a], vertices[v].position[a]);
            }
        }
        if (mn[0] > mx[0])
            continue;
        std::memcpy(piece.boundsMin, mn, sizeof(mn));
        std::memcpy(piece.boundsMax, mx, sizeof(mx));
        n.pieces.push_back(piece);
    }
    vk::overlay::MeshDesc md;
    md.vertices = n.vertices;
    md.indices = n.indices;
    md.position = {offsetof(RoadCompiledVertex, position), sizeof(RoadCompiledVertex), vk::gfx::VertexElement::float3};
    md.texcoord[0] = {offsetof(RoadCompiledVertex, uv0), sizeof(RoadCompiledVertex), vk::gfx::VertexElement::float2};
    md.texcoord[1] = {offsetof(RoadCompiledVertex, uv1), sizeof(RoadCompiledVertex), vk::gfx::VertexElement::float2};
    md.coverage = {offsetof(RoadCompiledVertex, alpha), sizeof(RoadCompiledVertex), vk::gfx::VertexElement::float1};
    md.pieces = n.pieces.data();
    md.pieceCount = static_cast<uint32_t>(n.pieces.size());
    md.name = file.c_str();
    n.mesh = vk::overlay::addMesh(md);
}

// The writer's order: the template's priority, then the road's order, as retail's queue sorts them.
int64_t orderOf(const RoadCompiled& road)
{
    const int32_t priority = road.m_template ? road.m_template->m_priority : 0;
    return (int64_t(priority) << 32) + int64_t(road.m_order);
}

} // namespace

// The Vulkan flavour's destructor: the native mesh, its material and its pool ranges. There are no
// D3D9 buffers.
RoadCompiled::~RoadCompiled()
{
    auto it = natives().find(this);
    if (it == natives().end())
        return;
    releaseNative(it->second);
    natives().erase(it);
}

// Retail's read (RoadCompiled.cpp, PE 0x1015B550), every version and in the same order, into memory:
// the header, the vertices (1.2's extra words skipped, the edge alpha 1 before 1.3), the 16-bit
// indices and, from 1.4, the chunk table the shared visibility reads. A missing file stops as
// retail's INT3 does.
void RoadCompiled::loadMesh(const std::string& file)
{
    renddx9abi::HostStream* const stream = ::dice::hfe::fileManager->open(
        renddx9abi::makeHostString(file), static_cast<renddx9abi::HostFileMode>(2),
        static_cast<renddx9abi::HostFileAccess>(0), 0);
    if (!stream)
    {
        std::fprintf(stderr, "[FRONTIER] dice::hfe::geom::RoadCompiled::loadMesh: %s is missing (retail breaks "
                             "into the debugger); stopping\n", file.c_str());
        std::fflush(stderr);
        std::abort();
    }

    stream->read(&m_versionMinor, 4);
    if (m_versionMajor <= 1 && m_versionMinor <= 2)
        logf("old compiled road version on %s; needs to be recompiled", file.c_str());

    stream->read(&m_origin, 12);
    stream->read(&m_radius, 4);
    stream->read(&m_worldBounds.min, 12);
    stream->read(&m_worldBounds.max, 12);
    refreshLocalBounds(*this);
    stream->read(&m_order, 4);
    stream->read(&m_vertexCount, 4);

    std::vector<RoadCompiledVertex> vertices;
    vertices.reserve(static_cast<int>(m_vertexCount) > 0 ? m_vertexCount : 0u);
    for (int v = 0; v < static_cast<int>(m_vertexCount); ++v)
    {
        RoadCompiledVertex out = {};
        float skipped12[3];
        float skipped16[4];
        stream->read(out.position, 12);
        if (m_versionMajor == 1 && m_versionMinor == 2)
            stream->read(skipped12, 12);
        stream->read(out.uv0, 8);
        stream->read(out.uv1, 8);
        if (m_versionMajor == 1 && m_versionMinor == 2)
            stream->read(skipped16, 16);
        if (m_versionMajor >= 1 && m_versionMinor >= 3)
            stream->read(&out.alpha, 4);
        else
            out.alpha = 1.0f;
        vertices.push_back(out);
    }

    std::vector<uint16_t> indices;
    stream->read(&m_indexCount, 4);
    if (m_indexCount > 0)
    {
        indices.resize(static_cast<size_t>(m_indexCount));
        stream->read(indices.data(), 2u * static_cast<unsigned int>(m_indexCount));
    }

    if (m_versionMajor >= 1 && m_versionMinor >= 4)
    {
        stream->read(&m_chunkCount, 4);
        unsigned int start = 0;
        unsigned int indexCount = 0;
        float radius = 0.0f;
        for (unsigned int i = 0; i < m_chunkCount; ++i)
        {
            Vec3 centre = {0.0f, 0.0f, 0.0f};
            stream->read(&start, 4);
            stream->read(&indexCount, 4);
            stream->read(&radius, 4);
            stream->read(&centre, 12);
            m_chunkStarts.push_back(start);
            m_chunkIndexCounts.push_back(indexCount);
            m_chunkRadii.push_back(radius);
            m_chunkCentres.push_back(centre);
            m_chunkVisible.push_back(false);
        }
        m_anyChunkVisible = 0;
    }
    stream->release();

    buildNative(*this, vertices, indices, file);
}

// Only the road renderer's walk reaches it, and the Vulkan world half empties that queue unread.
void RoadCompiled::draw()
{
    std::fprintf(stderr, "[FRONTIER] dice::hfe::geom::RoadCompiled::draw is not part of the native roads (M5.7: "
                         "they draw through the ground overlay); stopping\n");
    std::fflush(stderr);
    std::abort();
}

} // namespace geom
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

void roadsRender(bool on)
{
    using ::dice::hfe::geom::natives;
    using ::dice::hfe::geom::Native;
    using ::dice::hfe::geom::RoadCompiled;
    if (on != ::dice::hfe::geom::g_on)
    {
        ::dice::hfe::geom::g_on = on;
        overlay::setEnabled(on);
    }
    const uint32_t images = texture::images();
    const bool refresh = images != ::dice::hfe::geom::g_imagesSeen;
    ::dice::hfe::geom::g_imagesSeen = images;
    uint32_t placed = 0;
    for (auto& entry : natives())
    {
        RoadCompiled& road = *entry.first;
        Native& n = entry.second;
        if (!n.mesh)
            continue;
        if (refresh)
            material::standard::update(n.material, ::dice::hfe::geom::materialDesc(road));
        if (n.writer && std::memcmp(&n.placed, &road.m_transform, sizeof(n.placed)) == 0)
            continue;
        overlay::removeWriter(n.writer);
        const float* const m = road.m_transform.m;
        const float transform[12] = {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[12], m[13], m[14]};
        n.writer = overlay::addWriter(n.mesh, transform, ::dice::hfe::geom::orderOf(road));
        n.placed = road.m_transform;
        ++placed;
    }
    if (refresh && !natives().empty())
        overlay::invalidate();
    if (placed)
        ::dice::hfe::geom::logf("%u roads placed in the ground overlay (%zu live)", placed, natives().size());
}

} // namespace retail
} // namespace rendvk
