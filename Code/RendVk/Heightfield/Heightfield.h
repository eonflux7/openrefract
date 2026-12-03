// rend-rewrite M4.2: the heightfield, the ground the native terrain is drawn from.
//
// The ground is a list of height regions. Each is a grid of 16-bit samples over a world rectangle,
// with its own sample spacing, height scale and offset, a priority and the way its grid squares
// split into triangles. Any number of regions works, one included; where they overlap, the region
// of higher priority is the finer ground. For each region the heightfield holds a height texture
// and a normal texture computed from it on the GPU. Both are in the bindless table, and a table of
// the regions (Blocks.h) tells shaders where they are and how they map onto the world
// (Shaders/heightfield.slang), so any pass that needs the ground samples them.
//
// Nothing draws from the regions yet but the debug view (BF2_REND_VK_HEIGHTFIELD_DEBUG=1): the
// regions' grids as lines around the camera, coloured by their normals. The terrain's traversal
// and draw build on them (M4.4, M4.5).
//
// Native (README, Rules): it knows no level format; the retail layer turns the engine's heightmaps
// into regions (Import/TerrainHeights.h). Not thread-safe: the render thread only. Design:
// docs/subsystems/renderer/ (M4.2).
#ifndef RENDVK_HEIGHTFIELD_HEIGHTFIELD_H
#define RENDVK_HEIGHTFIELD_HEIGHTFIELD_H

#include "../Gfx/Device.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace rendvk {
namespace scene {
struct FrameRef;
}
namespace heightfield {

// How a grid square splits into two triangles (Blocks.h, kSplit*).
enum class Split : uint8_t
{
    antiDiagonal = 0,  // the diagonal from sample (c + 1, r) to (c, r + 1)
    mainDiagonal = 1,  // the diagonal from sample (c, r) to (c + 1, r + 1)
};

// One height region. Sample (c, r) lies at world x = originX + c * spacingX,
// z = originZ + r * spacingZ, and its height in metres is heights[r * columns + c] / 65535 *
// heightScale + heightOffset. The region covers the rectangle from sample (0, 0) to sample
// (columns - 1, rows - 1).
struct RegionDesc
{
    float originX = 0.0f;
    float originZ = 0.0f;
    float spacingX = 1.0f;  // metres between samples, above 0
    float spacingZ = 1.0f;
    uint32_t columns = 0;   // samples along x and z, at least 2 each
    uint32_t rows = 0;
    float heightScale = 1.0f;  // metres of a stored 65535
    float heightOffset = 0.0f; // metres of a stored 0
    int32_t priority = 0;
    Split split = Split::antiDiagonal;
    const uint16_t* heights = nullptr;  // columns * rows samples, rows along z; copied by load
    const char* name = nullptr;         // for logs and resource names
};

// A loaded region: its description (without the samples) and its textures.
struct Region
{
    RegionDesc desc;
    gfx::Texture heights;  // r16 unorm, columns x rows
    gfx::Texture normals;  // rg16 float: the unit normal's x and z, y positive
    std::vector<uint16_t> samples;  // the heights as loaded, columns * rows, rows along z
};

// Replaces the regions with `count` new ones: makes their textures, uploads the heights and queues
// the normals' computation, which runs before the next scene pass (update). Returns false, after
// logging why, if a description is invalid or a resource cannot be made; the heightfield is then
// empty.
bool load(const RegionDesc* regions, uint32_t count);

// Destroys the regions and the table. The heightfield is empty until the next load.
void release();

uint32_t regionCount();
// Counts the loads and releases, so a reader of the regions (the ground's quadtree) sees a change.
uint64_t generation();
const Region* region(uint32_t index);  // null past regionCount

// The region table's bindless buffer index (Blocks.h; Shaders/heightfield.slang), 0 while the
// heightfield is empty.
uint32_t table();

// Queues the normals of samples [firstColumn, lastColumn) x [firstRow, lastRow) of a region to be
// computed again from its heights, for heights that changed after load. load queues every sample.
void recomputeNormals(uint32_t region, uint32_t firstColumn, uint32_t firstRow, uint32_t lastColumn,
                      uint32_t lastRow);

// Points at which to read the ground back: for each, the height of the finest region that covers it
// (the one of highest priority), and that region's index, or -1 where none does.
struct QueryResult
{
    std::vector<float> heights;
    std::vector<int32_t> regions;
};

// Queues a query of the ground at world points (x, z pairs) on the GPU through
// Shaders/heightfield.slang, run by the next update after the normals; `done` gets the results
// there. Waits for the GPU, so it is for checks, not for every frame.
void query(std::vector<float> points, std::function<void(const QueryResult&)> done);

// Runs the queued work outside a pass, in the frame `cmd` belongs to: the normals' computation,
// then the queries. Called by the scene before its pass opens (scene::begin).
void update(gfx::CommandList& cmd);

// Draws the debug view inside the scene pass, when BF2_REND_VK_HEIGHTFIELD_DEBUG is set: each
// region's grid as lines over a window around the camera, where no region of higher priority
// covers it.
void drawDebug(gfx::CommandList& cmd, const scene::FrameRef& frame, const float cameraPosition[3]);

// Makes the pipelines. Called with the scene's (scene::prepare).
void prepare();

} // namespace heightfield
} // namespace rendvk

#endif // RENDVK_HEIGHTFIELD_HEIGHTFIELD_H
