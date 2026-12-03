// rend-rewrite M5.8: the froxel grid (decision 16).
//
// A view's frustum cut into cells: kFroxelTilesX by kFroxelTilesY screen tiles by kFroxelSlices depth
// slices, spaced evenly in the logarithm of the view depth from the near plane to the view's range
// (Froxel/Blocks.h). A list of bounded items (each an oriented box, written on the GPU by its
// producer) is binned into a view's grid each frame by a compute pass: every tile and every slice
// keeps a bit per item, set for the tiles the item's box covers on screen and the slices its depths
// cover, so a pixel finds the items of its cell by ANDing its tile's words with its slice's
// (Shaders/froxel.slang). Items keep the order their producer wrote them in, which the lookup walks;
// a list never overflows within its capacity. The grid knows no decals: the decals (Decal/Decal.h) are
// its first list, M6's clustered lights the next. Native (README, Rules). Design:
// docs/subsystems/renderer/ (M5.8).
#ifndef RENDVK_FROXEL_FROXEL_H
#define RENDVK_FROXEL_FROXEL_H

#include "Blocks.h"

#include "../Gfx/Device.h"
#include "../Scene/Scene.h"

#include <cstdint>

namespace rendvk {
namespace froxel {

// The grid of `view` drawn into a target of `width` by `height` pixels.
gpu::FroxelGrid grid(const scene::View& view, uint32_t width, uint32_t height);

// A list of up to `capacity` items, binned into one view's grid each frame.
class List
{
public:
    // Makes the list's buffers for `capacity` items (rounded up to 32). False, after the graphics layer
    // logged why, when one cannot be made.
    bool reserve(uint32_t capacity, const char* name);

    // Records the binning on `cmd`, outside a pass: zeroes the bits, then bins the items whose bounds
    // (gpu::FroxelBounds) lie from byte `boundsOffset` of the bindless buffer `bounds`, as many as the
    // 32-bit count at byte `countOffset` of `countBuffer` says (at most the capacity), with the camera
    // of the frame constants `frame` and its grid `g`.
    void bin(gfx::CommandList& cmd, const scene::FrameRef& frame, const gpu::FroxelGrid& g, uint32_t bounds,
             uint32_t boundsOffset, uint32_t countBuffer, uint32_t countOffset);

    // The list as a surface reads it, with its count at `countBuffer` and `countOffset`; buffers.x 0
    // before reserve().
    gpu::FroxelList block(uint32_t countBuffer, uint32_t countOffset) const;

    uint32_t capacity() const { return capacity_; }
    void release();

private:
    gfx::Buffer tiles_;
    gfx::Buffer slices_;
    uint32_t capacity_ = 0;
};

// Makes the binning pipeline. Called with the scene's (scene::prepare).
void prepare();
// Forgets the pipeline. Called with the scene's (scene::release).
void release();

} // namespace froxel
} // namespace rendvk

#endif // RENDVK_FROXEL_FROXEL_H
