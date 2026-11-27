// rend-rewrite M2.9: the terrain on the GPU.
//
// Load: the terrain's geometry goes into the device's geometry pool when the terrain file loads
// (the Vulkan Terrain::loadLodTablesAndBaseGrid, the ring's buildSurroundingGeometry,
// QuadPatch::load and SurroundingPatch::load, Terrain/*.inc) and stays there until its owner is
// destroyed; the owners have no D3D9 buffers. Each range holds the bytes the D3D9 body writes into
// the matching D3D9 buffer. The detail layers' own index buffers are not loaded: one pass draws
// every layer (below).
//
// Draw: the terrain draws in one pass into the scene (Shaders/terrain.slang), where retail draws
// it twice (the lightmap into a screen-size light target, then the colour passes, one per detail
// layer): every visible node of every patch with the LOD index buffer, the colour map lit by the
// patch's lightmap and the terrain's sun and GI colours (the frame constants), the low-detail
// textures and, at LOD 0, the patch's detail layers blended by its detail maps and faded out with
// the geomorph. The surrounding patches out to the horizon draw after the world queues, as retail
// draws them. The CPU half (the culler's LOD and visibility, the crack fixup, the morph limits)
// stays retail; the Vulkan world pass (Terrain/TerrainWorldPass.inc) hands its results over in a
// Frame. No D3D or engine type appears here. Design: docs/rend-rewrite/ (M2.9).
#ifndef RENDVK_TERRAIN_TERRAIN_H
#define RENDVK_TERRAIN_TERRAIN_H

#include "../Gfx/Device.h"

#include <cstdint>
#include <vector>

namespace rendvk {
namespace terrain {

// The terrain's own geometry (Terrain::m_gpuGeometry).
struct TerrainGeometry
{
    // The LOD index buffer every patch draws from: 16-bit indices into a patch's vertices.
    gfx::PoolRange lodIndices;
    // Compact content: the base grid's (patchSize + 1)^2 four-byte vertices (column, row and border
    // code as D3DCOLOR bytes), the first stream of every patch. None for single-stream content.
    gfx::PoolRange baseGrid;
    // The surrounding ring's two grids: short2 x and z, then the texture coordinates as float2
    // (12-byte vertices) or half2 (8-byte vertices, m_halfFloatSurrounding); 16-bit indices.
    gfx::PoolRange sideVertices;
    gfx::PoolRange sideIndices;
    gfx::PoolRange cornerVertices;
    gfx::PoolRange cornerIndices;
};

// One patch's vertices (QuadPatch::m_gpuGeometry), (patchSize + 1)^2 of them: 20 bytes with the
// base grid (compact: height float, morph deltas float3, normal colour) or 24 bytes alone (the grid
// colour, height, morph deltas, normal colour).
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

// Logs the terrain's loaded geometry: patch and ring counts and their bytes, the pool's state.
// Called when a terrain's load half is done.
void logLoad(const TerrainGeometry& terrain, uint32_t patches, uint64_t patchBytes, uint32_t ringPatches,
             uint64_t ringBytes);

constexpr int kDetailLayers = 6;  // two detail maps of three channels

// One detail texture of the terrain (TerrainDetailTexture): drawn on the top plane with
// `tiling[2]`, or, for a plane-mapped layer, on all three planes with the side texture on the two
// vertical ones (`tiling[0]`, `tiling[1]`, offset `tiling[3]` along the height).
struct DetailTexture
{
    gfx::Texture texture;
    gfx::Texture side;
    bool planeMap = false;
    float tiling[4] = {2.0f, 2.0f, 32.0f, 0.0f};
};

// One visible patch.
struct Patch
{
    const PatchGeometry* geometry = nullptr;
    float origin[2] = {0.0f, 0.0f};  // world x and z of its first vertex
    gfx::Texture colormap;
    gfx::Texture lightmap;
    gfx::Texture lowDetail;          // the low-detail component map
    gfx::Texture detail[2];          // the detail maps: a layer's weight per channel
    uint32_t layers = 0;             // bit i: detail layer i is drawn on this patch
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
    gfx::Texture colormap;
    gfx::Texture lowDetail;
};

// What one frame of the terrain draws, filled by the world pass from the Terrain object.
struct Frame
{
    const TerrainGeometry* geometry = nullptr;
    bool compact = false;          // patches read the base grid
    bool halfFloatRing = false;    // the ring's texture coordinates and normals are halves
    float primaryScale[3] = {};    // world units per grid step (x, z) and per height unit (y)
    float secondaryScale[3] = {};  // the ring's
    uint32_t patchSize = 0;        // grid steps per patch side
    float camera[4] = {};          // world x, y, z; w: the camera's height above the terrain plus 1
    float morphLimits[3][2] = {};  // per LOD: the squared-distance scale and bias of the geomorph
    float morphSelector[3][4] = {};  // per LOD: which morph delta the geomorph blends in
    float morphAdder[3][3][4] = {};  // per LOD and border code: the morph delta always added
    float farTiling[4] = {};       // the low-detail texture's side tiling x, y, top tiling, y offset
    gfx::Texture lowDetailTexture; // the terrain's low-detail texture (TEXLAYER4)
    DetailTexture details[kDetailLayers];
    std::vector<Patch> patches;
    std::vector<Range> ranges;

    // The ring.
    float ringFarTiling[4] = {};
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
