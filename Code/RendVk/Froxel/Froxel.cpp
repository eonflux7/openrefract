// rend-rewrite M5.8: the froxel grid (Froxel.h). Native (README, Rules).
#include "Froxel.h"

#include "../D3D9Off/Bridge.h"

#include <algorithm>
#include <cmath>

namespace rendvk {
namespace froxel {

namespace {

// Shaders/froxelbin.slang, BinPush.
struct BinPush
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t bounds;
    uint32_t boundsOffset;
    uint32_t countBuffer;
    uint32_t countOffset;
    uint32_t tileBits;
    uint32_t sliceBits;
    uint32_t words;
    uint32_t capacity;
    uint32_t pad0;
    uint32_t pad1;
    gpu::FroxelGrid grid;
};
static_assert(sizeof(BinPush) == 80, "BinPush matches froxelbin.slang");

constexpr uint32_t kTiles = gpu::kFroxelTilesX * gpu::kFroxelTilesY;

gfx::Pipeline& binPipeline()
{
    static gfx::Pipeline p;
    return p;
}

} // namespace

gpu::FroxelGrid grid(const scene::View& view, uint32_t width, uint32_t height)
{
    gpu::FroxelGrid g{};
    g.tile.x = width ? float(gpu::kFroxelTilesX) / float(width) : 0.0f;
    g.tile.y = height ? float(gpu::kFroxelTilesY) / float(height) : 0.0f;
    const float nearPlane = std::max(view.nearPlane, 0.01f);
    const float range = std::max(view.range > 0.0f ? view.range : view.farPlane, nearPlane * 2.0f);
    // slice = log2(d / near) / log2(range / near) * slices
    g.tile.z = float(gpu::kFroxelSlices) / std::log2(range / nearPlane);
    g.tile.w = -std::log2(nearPlane) * g.tile.z;
    g.depth.x = nearPlane;
    g.depth.y = range;
    return g;
}

bool List::reserve(uint32_t capacity, const char* name)
{
    gfx::Device* const device = bridge::device();
    capacity = (capacity + 31) / 32 * 32;
    if (!device || capacity == 0)
        return false;
    if (tiles_ && slices_ && capacity_ >= capacity)
        return true;
    release();
    const uint64_t words = capacity / 32;
    gfx::BufferDesc bd;
    bd.usage = gfx::BufferUsage::storage;
    bd.memory = gfx::Memory::gpu;
    bd.size = uint64_t(kTiles) * words * 4;
    bd.name = name;
    tiles_ = device->createBuffer(bd);
    bd.size = uint64_t(gpu::kFroxelSlices) * words * 4;
    slices_ = device->createBuffer(bd);
    if (!tiles_ || !slices_)
    {
        release();
        return false;  // logged by the graphics layer
    }
    capacity_ = capacity;
    return true;
}

void List::bin(gfx::CommandList& cmd, const scene::FrameRef& frame, const gpu::FroxelGrid& g, uint32_t bounds,
               uint32_t boundsOffset, uint32_t countBuffer, uint32_t countOffset)
{
    gfx::Device* const device = bridge::device();
    gfx::Pipeline& pipeline = binPipeline();
    if (!device || !tiles_ || !slices_ || !pipeline)
        return;
    const uint32_t words = capacity_ / 32;
    cmd.fill(tiles_, 0, uint64_t(kTiles) * words * 4, 0);
    cmd.fill(slices_, 0, uint64_t(gpu::kFroxelSlices) * words * 4, 0);
    BinPush push{};
    push.frameBuffer = frame.buffer;
    push.frameOffset = frame.offset;
    push.bounds = bounds;
    push.boundsOffset = boundsOffset;
    push.countBuffer = countBuffer;
    push.countOffset = countOffset;
    push.tileBits = device->descriptor(tiles_);
    push.sliceBits = device->descriptor(slices_);
    push.words = words;
    push.capacity = capacity_;
    push.grid = g;
    cmd.dispatch(pipeline, &push, sizeof(push), (capacity_ + 63) / 64, 1, 1, "froxel bin");
}

gpu::FroxelList List::block(uint32_t countBuffer, uint32_t countOffset) const
{
    gpu::FroxelList l{};
    gfx::Device* const device = bridge::device();
    if (!device || !tiles_ || !slices_)
        return l;
    l.buffers.x = device->descriptor(tiles_);
    l.buffers.y = device->descriptor(slices_);
    l.buffers.z = countBuffer;
    l.buffers.w = countOffset;
    l.shape.x = capacity_ / 32;
    return l;
}

void List::release()
{
    gfx::Device* const device = bridge::device();
    if (device)
    {
        device->destroy(tiles_);
        device->destroy(slices_);
    }
    tiles_ = gfx::Buffer();
    slices_ = gfx::Buffer();
    capacity_ = 0;
}

void prepare()
{
    gfx::Device* const device = bridge::device();
    gfx::Pipeline& pipeline = binPipeline();
    if (!device || pipeline)
        return;
    gfx::ComputePipelineDesc cd;
    cd.module = "froxelbin";
    cd.entry = "csBin";
    cd.name = "froxel bin";
    pipeline = device->createComputePipeline(cd);
}

void release()
{
    binPipeline() = gfx::Pipeline();
}

} // namespace froxel
} // namespace rendvk
