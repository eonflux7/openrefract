// rend-rewrite M2.6: mesh geometry in the device's geometry pool.
//
// A mesh template's vertex and index data go into pool ranges when the template loads and stay
// there until the template is destroyed; the template then has no D3D9 buffers. Static meshes since
// M2.6 (the Vulkan StaticMeshTemplate::buildVertexBuffers and buildIndexBuffer,
// Mesh/StaticMeshBuffers.inc), bundled meshes since M3.11 and skinned meshes since M3.12 in layouts
// of their own (below). The static streams hold the bytes the D3D9 bodies
// write into their buffers, so a stream is decoded as D3D9 reads that buffer; shaders read them through the bindless table (Shaders/bindless.slang, loadElement).
// No D3D type appears in this header. Design: docs/subsystems/renderer/ (M2.6).
#ifndef RENDVK_MESH_MESH_H
#define RENDVK_MESH_MESH_H

#include "../Gfx/Resources.h"

#include <cstdint>

namespace rendvk {
namespace mesh {

// What a vertex element holds.
enum class Usage : uint8_t
{
    position,
    normal,
    texcoord,
    tangent,
    joints,            // up to four joint indices (GpuScene/GpuScene.h, setJoints)
    jointWeights,      // their weights; without them a vertex follows its first joint alone
    textureTransform,  // the index of the instance's texture transform the vertex uses (x)
    // M5.4: x, y the wind's bend and flutter weights in metres per unit of strength (Wind/Wind.h;
    // 0 at a plant's root), z the vertex's occlusion (1 open); the scene bends such a vertex by the
    // wind in every pass that draws it (Shaders/meshscene.slang, meshVertex).
    foliage,
};

// One element of a stream's vertex: what it holds (`usage`, `index` telling sets of the same
// usage apart), how it is stored (`type`, decoded by loadElement in Shaders/bindless.slang) and
// where it starts in the vertex.
struct Element
{
    Usage usage = Usage::position;
    uint8_t index = 0;
    gfx::VertexElement type = gfx::VertexElement::unused;
    uint8_t offset = 0;
};

// One vertex stream of a vertex range: its first vertex starts `offset` bytes after the range's
// start, vertices are `stride` bytes apart, and each holds `elementCount` elements. A stride of 0
// means the stream does not exist.
struct Stream
{
    static const int kMaxElements = 8;
    uint32_t offset = 0;
    uint32_t stride = 0;
    Element elements[kMaxElements];
    uint8_t elementCount = 0;

    // Appends an element; returns false when the stream already holds kMaxElements.
    bool add(Usage usage, uint8_t index, gfx::VertexElement type, uint8_t offset);
};

// A mesh template's geometry, for every mesh type: its vertex streams one after another in
// `vertices`, and its 16-bit indices in `indices`. Materials address them with the template's own
// vertex and index starts, as D3D9 draws do. Each type fills the stream slots in its own order;
// what a stream holds is told by its elements, and the bytes are the ones the type's D3D9 body
// writes into the matching D3D9 buffer.
//
// Static meshes (Mesh/StaticMeshBuffers.inc), slot by slot as the template's D3D9 buffers:
// - 0, m_vertexStream: position, normal and the first texture coordinates. Compressed
//   (StaticMeshTemplate::getCompressVertexData, 16 bytes): position short4 at 0, x, y, z to be
//   multiplied by the template's decompress scale, w the file's tangent flip byte (1 for roads); normal
//   dec3n or colour at 8, as the device's caps chose (packNormal); texture coordinates short2 at
//   12, times the template's uv scale. Uncompressed (32 bytes): float3, float3, float2.
// - 1 to 5, m_uvStreams[0..4]: the extra texture coordinate sets D3D9 creates (texcoord 1 to 5),
//   short2 (compressed) or float2.
// - 6, m_tangentStream: the first tangent as short4n, w the bitangent's sign (+1 or -1: the bitangent is
//   w * cross(normal, tangent)), from the file's flip byte (M3.5). Not the D3D9 body's bytes.
// - 7, a vegetation template's wind weights and occlusion (Usage::foliage, half4), from the retail
//   import (Import/StaticMesh.h, staticWind; M5.5). No D3D9 buffer has them.
struct Geometry
{
    static const int kMaxStreams = 8;
    gfx::PoolRange vertices;
    gfx::PoolRange indices;
    Stream streams[kMaxStreams];
    uint32_t vertexCount = 0;
    uint32_t indexCount = 0;
    // What a shader multiplies decoded positions (x, y, z) and texture coordinates by: a static
    // template's decompress scale and uv scale (M2.7), 1 for uncompressed data.
    float positionScale[3] = {1.0f, 1.0f, 1.0f};
    float texcoordScale = 1.0f;
};

// Bundled meshes (Import/BundledMesh.cpp, since M3.11) have one stream in slot 0, in a layout of
// the renderer's own rather than the D3D9 body's: position float3 at 0, normal short4n at 12, the
// tangent short4n at 20 (w the bitangent's sign, as for static meshes), texture coordinates float2
// at 28 and the vertex's part as its joint (ubyte4, x) at 36; 40 bytes. A mesh with animated
// texture coordinates adds its second set (float2 at 40) and the texture transform index (ubyte4,
// x, at 48); 52 bytes.
//
// Skinned meshes (Import/SkinnedMesh.cpp, since M3.12) likewise: position float3 at 0, normal and
// tangent short4n at 12 and 20, texture coordinates float2 at 28, two joints (ubyte4, x and y; 255 for
// none) at 36 and their weights (ubyte4n, x and y, summing to 1) at 40; 44 bytes.

// The static mesh's stream slots (Geometry).
enum StaticSlot
{
    staticBase = 0,
    staticUv0 = 1,   // to staticUv0 + 4
    staticTangent = 6,
    staticFoliage = 7,  // M5.5: vegetation only
};

// Lays out `stream`'s `count` vertices of `stride` bytes at the end of a range being planned that
// is `size` bytes long so far, 16-byte aligned, and grows `size` past it. Its elements are kept.
void place(Stream& stream, uint64_t& size, uint32_t count, uint32_t stride);

// Allocates a pool range of `size` bytes and uploads `data` into it. Returns the null range, after
// logging why with `name`, when there is no device or the pool refuses.
gfx::PoolRange upload(const void* data, uint64_t size, const char* name);

// Builds `out`, a geometry of `count` vertices in `source`'s layout (M5.12: thinned leaf cards):
// vertex i is source vertex sources[i] copied in every stream, from `bytes` (the source's vertex
// range as it was uploaded), with its position replaced by positions[3 i .. 3 i + 2] in the source's
// units (decoded and scaled). A short4 position gets a scale of its own fitted to the new positions,
// its w kept; a float3 one is written as it is. `indices` (`indexCount` of them) become its indices.
// Returns false, after logging why with `name`, for a source position of another type, a source
// vertex past `sourceCount`, or an upload the pool refuses.
bool derive(const Geometry& source, const void* bytes, uint32_t sourceCount, const uint32_t* sources,
            const float* positions, uint32_t count, const uint16_t* indices, uint32_t indexCount, const char* name,
            Geometry& out);

// Logs to stderr that a template's geometry was not loaded, and why.
void logNotLoaded(const char* name, const char* why);

// Gives the geometry's ranges back to the pool (once the GPU is done with them) and clears it.
// Without a device (destroyed at quit before the template) there is nothing left to give back.
void release(Geometry& geometry);

// Counts one template's uploaded bytes, and gives the running totals (since start-up, freed ranges
// included) and the pool's state as a line for the load log.
void countLoad(uint64_t vertexBytes, uint64_t indexBytes);
const char* totalsLine();

} // namespace mesh
} // namespace rendvk

#endif // RENDVK_MESH_MESH_H
