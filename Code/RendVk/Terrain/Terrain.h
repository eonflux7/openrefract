// rend-rewrite M2.9, M3.10: the terrain on the GPU.
//
// Load: the terrain's geometry goes into the device's geometry pool when the terrain file loads
// (the Vulkan Terrain::loadLodTablesAndBaseGrid, the ring's buildSurroundingGeometry,
// QuadPatch::load and SurroundingPatch::load, Terrain/*.inc) and stays there until its owner is
// destroyed; the owners have no D3D9 buffers. Each range holds the bytes the D3D9 body writes into
// the matching D3D9 buffer. The detail layers' own index buffers are not loaded: one pass draws
// every layer (below). Compact terrain (a base grid shared by every patch) is not ported: no
// vanilla level uses it (decision 12), so its load logs and the terrain is not drawn.
//
// Draw: the terrain draws in one pass into the scene (Shaders/terrain.slang), where retail draws
// it twice (the lightmap into a screen-size light target, then the colour passes, one per detail
// layer): every visible node of every patch with the LOD index buffer. Since M3.10 its surface is
// the native terrain surface (Material/TerrainSurface.h): each patch and each ring patch is a
// tile, with the material instances the retail import made (Import/Terrain.h), and a patch's
// lightmap gives the shadow and occlusion inputs. The surrounding patches out to the horizon draw
// after the world queues, as retail draws them. The CPU half (the culler's LOD and visibility, the
// crack fixup, the morph limits) stays retail; the Vulkan world pass (Terrain/TerrainWorldPass.inc)
// hands its results over in a Frame. This geometry is the retail layer's until M4 replaces it. No
// D3D or engine type appears here. Design: docs/rend-rewrite/ (M2.9, M3.10).
#ifndef RENDVK_TERRAIN_TERRAIN_H
#define RENDVK_TERRAIN_TERRAIN_H

#include "../Gfx/Device.h"
#include "../Material/TerrainSurface.h"

#include <cstdint>
#include <vector>

namespace rendvk {
namespace terrain {

// The terrain's own geometry (Terrain::m_gpuGeometry).
struct TerrainGeometry
{
    // The LOD index buffer every patch draws from: 16-bit indices into a patch's vertices.
    gfx::PoolRange lodIndices;
    // The surrounding ring's two grids: short2 x and z, then the texture coordinates as float2
    // (12-byte vertices) or half2 (8-byte vertices, m_halfFloatSurrounding); 16-bit indices.
    gfx::PoolRange sideVertices;
    gfx::PoolRange sideIndices;
    gfx::PoolRange cornerVertices;
    gfx::PoolRange cornerIndices;
};

// One patch's vertices (QuadPatch::m_gpuGeometry), (patchSize + 1)^2 of them: 24 bytes (the grid
// colour, height, morph deltas, normal colour). None for compact content.
struct PatchGeometry
{
    gfx::PoolRange vertices;
    uint32_t stride = 0;
};

// One surrounding patch's vertices (SurroundingPatch::m_gpuGeometry): a float height per ring grid
// vertex from the range's start, then the normals at `normalOffset`, float3 (12 bytes) or half4
// (8 bytes, m_halfFloatSurrounding).
struct RingPatchGeometry
{
    gfx::PoolRange vertices;
    uint32_t normalOffset = 0;
    uint32_t normalStride = 0;
};

// Allocates a pool range of `size` bytes and uploads `data` into it; the null range, logged with
// `what`, when there is no device or the pool refuses.
gfx::PoolRange upload(const void* data, uint64_t size, const char* what);

// Gives the ranges back to the pool (once the GPU is done with them) and clears the record.
void release(gfx::PoolRange& range);
void release(TerrainGeometry& g);
void release(PatchGeometry& g);
void release(RingPatchGeometry& g);

// Logs the terrain's loaded geometry: the compact flag, patch and ring counts and their bytes, the
// pool's state.
// Called when a terrain's load half is done.
void logLoad(const TerrainGeometry& terrain, bool compact, uint32_t patches, uint64_t patchBytes, uint32_t ringPatches,
             uint64_t ringBytes);

// One visible patch.
struct Patch
{
    const PatchGeometry* geometry = nullptr;
    float origin[2] = {0.0f, 0.0f};  // world x and z of its first vertex
    material::terrain::Tile tile;
    gfx::Texture lightmap;           // green: the sun's visibility; blue: the sky's
};

// One draw: indices of the LOD index buffer drawn with patch `patch`'s vertices at LOD `lod`.
struct Range
{
    uint32_t patch = 0;
    uint32_t lod = 0;
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
};

// One visible surrounding patch.
struct RingPatch
{
    const RingPatchGeometry* geometry = nullptr;
    bool corner = false;           // the corner grid, else the side grid
    float placement[16] = {};      // the grid's x and z into the world (D3D9 row-vector order)
    material::terrain::Tile tile;
};

// What one frame of the terrain draws, filled by the world pass from the Terrain object.
struct Frame
{
    const TerrainGeometry* geometry = nullptr;
    material::Instance patchMaterial;  // the terrain surface instances (Import/Terrain.h)
    material::Instance ringMaterial;
    bool halfFloatRing = false;    // the ring's texture coordinates and normals are halves
    float primaryScale[3] = {};    // world units per grid step (x, z) and per height unit (y)
    float secondaryScale[3] = {};  // the ring's
    uint32_t patchSize = 0;        // grid steps per patch side
    float camera[4] = {};          // world x, y, z; w: the camera's height above the terrain plus 1
    float morphLimits[3][2] = {};  // per LOD: the squared-distance scale and bias of the geomorph
    float morphSelector[3][4] = {};  // per LOD: which morph delta the geomorph blends in
    float morphAdder[3][3][4] = {};  // per LOD and border code: the morph delta always added
    std::vector<Patch> patches;
    std::vector<Range> ranges;
    std::vector<RingPatch> ring;
};

// Draws the frame's patch ranges into the scene pass open on `cmd` with the frame constants
// scene::frame() names.
void drawPatches(gfx::CommandList& cmd, const Frame& frame);

// Draws the frame's surrounding patches into the scene pass open on `cmd`.
void drawRing(gfx::CommandList& cmd, const Frame& frame);

// Makes the pipelines and samplers. Called with the scene's (scene::prepare); later calls do
// nothing.
void prepare();

} // namespace terrain
} // namespace rendvk

#endif // RENDVK_TERRAIN_TERRAIN_H
