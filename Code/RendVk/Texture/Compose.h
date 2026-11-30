// rend-rewrite M4.3: texture composition, a BC1 texture made on the GPU from a grid of source
// textures.
//
// The output is a grid of square cells, each filled from the source textures of its cell
// (Cell): any size and format the GPU samples, turned by a quarter turn or mirrored if the cell
// says so. A source as fine as the output is read texel for texel, from its own mip of the same
// density where it has one, else as the mean of the box of its texels under each output texel; a
// coarser source is filtered bilinearly. Each mip level is encoded to BC1 block by block and copied
// in. The mips stop where a cell is one block (4 texels), so no level mixes two cells. Two kinds:
//
// - colour: the cell's first source, its red, green and blue as stored (a colour texture is read
//   through its plain view, so sRGB values stay sRGB); a cell without a source takes `absent`.
// - weights: up to kMaxLayers layer weights, each a channel of one of the cell's two sources,
//   zeroed where the cell's layer mask leaves the layer out and normalised to sum to 1 (0 where
//   nothing is left). Layer i is channel i % 3 (red, green, blue) of array slice i / 3, so the
//   texture is a 2D array of ceil(layers / 3) slices, and the mips average normalised weights.
//
// The texture is made at once, so its bindless index can be handed out, and filled by the next
// update, before the scene pass that first samples it; the work runs in the order it was queued, so a
// composed texture can be a source of a later one. Native (README, Rules): any content can use it.
// Not thread-safe: the render thread only. Design: docs/rend-rewrite/ (M4.3).
#ifndef RENDVK_TEXTURE_COMPOSE_H
#define RENDVK_TEXTURE_COMPOSE_H

#include "../Gfx/Device.h"

#include <cstdint>

namespace rendvk {
namespace compose {

constexpr uint32_t kMaxLayers = 8;

// A cell's orientation: the source coordinate of a point in the cell, whose (u, v) run along the
// output's x and y from 0 to 1, is (u, v) swapped if kSwap, then u = 1 - u if kFlipU and v = 1 - v
// if kFlipV.
enum : uint8_t
{
    kSwap = 1,
    kFlipU = 2,
    kFlipV = 4,
};

struct Cell
{
    gfx::Texture sources[2];   // colour: the first; weights: the layers' two sources. Null: absent
    uint8_t orientation = 0;
    uint32_t layerMask = ~0u;  // weights: bit i keeps layer i in this cell
};

enum class Kind : uint8_t
{
    colour,
    weights,
};

// Where a weight layer is read: a channel (0 red to 3 alpha) of a cell's source 0 or 1.
struct LayerSource
{
    uint8_t source = 0;
    uint8_t channel = 0;
};

struct Desc
{
    Kind kind = Kind::colour;
    uint32_t columns = 0;   // cells along x and y
    uint32_t rows = 0;
    uint32_t cellSize = 0;  // texels per cell side at mip 0: a power of two, at least 4
    uint32_t layerCount = 0;  // weights: at most kMaxLayers
    LayerSource layers[kMaxLayers];
    float absent[3] = {1.0f, 1.0f, 1.0f};  // colour: a cell without a source
    const char* name = nullptr;  // for logs and the texture's name
};

// The texture's mip levels for a cell size: down to 4 texels a cell.
uint32_t mipLevels(uint32_t cellSize);

// The texture's bytes on the GPU.
uint64_t bytes(const Desc& desc);

// Makes the texture (bc1Unorm, with an sRGB view; for weights a 2D array) and queues its filling
// from `cells`, columns * rows of them, row after row along y. Returns the null handle, after
// logging why, for an invalid description or when the texture cannot be made.
gfx::Texture compose(const Desc& desc, const Cell* cells);

// Drops the texture's queued filling, if any, and destroys it.
void destroy(gfx::Texture texture);

// Runs the queued work outside a pass, in the frame `cmd` belongs to. Called by the scene before
// its pass opens (scene::begin).
void update(gfx::CommandList& cmd);

// Makes the pipeline. Called with the scene's (scene::prepare).
void prepare();

// Drops the queued work. Called with the scene's release.
void release();

} // namespace compose
} // namespace rendvk

#endif // RENDVK_TEXTURE_COMPOSE_H
