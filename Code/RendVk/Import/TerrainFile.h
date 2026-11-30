// rend-rewrite M4.6: the retail import of terraindata.raw, part of the retail layer (README, Rules).
//
// Since M4.6 the Vulkan flavour's terrain object (Adapter/Terrain.cpp) has no patches, ring
// geometry, LOD tables or culler: the native ground draws the terrain from the heightmap cluster
// (Import/TerrainHeights.h). What the rest of the terrain still needs from the file is read here,
// as Terrain::load reads it (version 0x18 or later):
//
// - the header into the terrain object's own fields, which the engine's readers and the surface
//   import read: the scales, the patch size and count, the map base names, the far tiling, the sun,
//   GI and water colours;
// - the detail textures (the surface's layers) and the low-detail texture, under retail's mip classes
//   and its low-quality rule;
// - per patch, in file order: its grid position, its height range, its corner in world units, the
//   detail layers it has, and its maps (colour, the two detail maps, low detail, lightmap), loaded by
//   name as retail loads them;
// - the surrounding ring's slots, with each slot's placement and its colour and low-detail maps.
//
// The patches' vertices and detail layer index lists, the LOD tables, the ring's heights and
// normals and the culler's tree are skipped. Earlier versions, and compact content (decision 12 of
// M3), are refused with a log line; no vanilla level is either.
#ifndef RENDVK_IMPORT_TERRAIN_FILE_H
#define RENDVK_IMPORT_TERRAIN_FILE_H

#include <cstdint>
#include <string>
#include <vector>

namespace dice {
namespace hfe {
namespace geom {
class Terrain;
} // namespace geom
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

// One patch of the file.
struct TerrainFilePatch
{
    int gridX = 0, gridZ = 0;          // grid position from the centre patch, in patches
    float minHeight = 0.0f;            // the patch's height range, as the file gives it
    float maxHeight = 0.0f;
    float worldX = 0.0f, worldZ = 0.0f;  // world x and z of its first vertex
    uint32_t layers = 0;               // bit i: the patch has detail layer i (any quality)
    bool noDetail = false;             // no layer below the detail texture count (sea floor)
    // The maps, as engine textures with a reference each (null where retail loads none).
    void* colormap = nullptr;
    void* detailMap[2] = {nullptr, nullptr};
    void* lowDetailmap = nullptr;
    void* lightmap = nullptr;
};

// One slot of the surrounding ring.
struct TerrainFileRing
{
    bool present = false;
    bool corner = false;     // slots 0, 2, 4, 6
    // The ring patch's grid (x, z) into the world: x * m00 + z * m10 + m30, x * m01 + z * m11 + m31
    // (row-vector order, as retail's SurroundingPatch::placement).
    float placement[16] = {};
    void* colormap = nullptr;
    void* lowDetailmap = nullptr;
};

struct TerrainFile
{
    std::vector<TerrainFilePatch> patches;  // file order: the engine's patch index
    TerrainFileRing ring[8];
};

// Reads `path` for terrain `t`: its header fields, detail and low-detail textures and the records
// above, into a new t.m_vkFile. False, logged, when the file cannot be read or is a version or form
// this does not read; the terrain then has no patches. The heightmap cluster's primary must be
// loaded (the ring's grid size follows from it).
bool loadTerrainFile(::dice::hfe::geom::Terrain& t, const std::string& path);

// Applies a change of t.m_lowQuality, as retail's reloadForLowQuality does: at low quality the
// detail textures and the patches' detail maps are released; otherwise they are loaded again from
// the file.
void reloadTerrainQuality(::dice::hfe::geom::Terrain& t);

// Releases the patches' and the ring's maps, the detail and low-detail textures and the records.
void releaseTerrainFile(::dice::hfe::geom::Terrain& t);

} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_TERRAIN_FILE_H
