// rend-rewrite: per-frame transient memory (Device.h: transient).
//
// Each frame slot owns a list of upload-memory blocks, filled front to back while its frame is
// built. When the slot is opened again, after the GPU has passed the slot's last serial, the
// blocks are reused from the start. A frame that needs more than its blocks hold gets another
// block, which the slot keeps; the blocks therefore settle at the most one frame has needed.
#include "DeviceImpl.h"
#include "Timing.h"

#include <algorithm>

namespace rendvk {
namespace gfx {

namespace {

constexpr uint64_t kTransientBlockBytes = 4ull << 20;
constexpr uint32_t kMaxTransientAlignment = 256;

} // namespace

bool Device::Impl::openFrame()
{
    if (frameOpen)
        return true;
    Frame& f = frames[frameIndex];
    if (f.serial)
    {
        TimerWait wait(timer);
        if (!waitFor(f.serial))
            return false;
    }
    if (timer)
        timer->collect(device, frameIndex);
    f.transientBlock = 0;
    f.transientUsed = 0;
    f.transientBytes = 0;
    frameOpen = true;
    return true;
}

void Device::Impl::discardFrame()
{
    Frame& f = frames[frameIndex];
    f.transientBlock = 0;
    f.transientUsed = 0;
    f.transientBytes = 0;
}

TransientAllocation Device::transient(uint64_t size, uint32_t alignment)
{
    Impl& d = *impl_;
    if (size == 0 || alignment == 0 || (alignment & (alignment - 1)) != 0 || alignment > kMaxTransientAlignment)
    {
        logf("transient: %llu bytes at alignment %u refused", static_cast<unsigned long long>(size), alignment);
        return TransientAllocation();
    }
    if (!d.openFrame())
        return TransientAllocation();

    Impl::Frame& f = d.frames[d.frameIndex];
    auto take = [&](size_t index, uint64_t at) {
        const Buffer block = f.transientBlocks[index];
        const BufferRecord& r = *d.buffers.get(block);
        f.transientUsed = at + size;
        f.transientBytes += size;
        d.transientPeak = std::max(d.transientPeak, f.transientBytes);
        TransientAllocation a;
        a.data = static_cast<uint8_t*>(r.mapped) + at;
        a.address = r.address + at;
        a.buffer = block;
        a.offset = at;
        const uint32_t uniforms = f.transientUniforms[index];
        if (uniforms && at % kUniformStride == 0 && at < kTransientUniformBytes)
            a.uniform = uniforms + static_cast<uint32_t>(at / kUniformStride);
        return a;
    };
    while (f.transientBlock < f.transientBlocks.size())
    {
        const Buffer block = f.transientBlocks[f.transientBlock];
        const uint64_t at = (f.transientUsed + alignment - 1) & ~uint64_t(alignment - 1);
        if (at + size <= d.buffers.get(block)->size)
            return take(f.transientBlock, at);
        ++f.transientBlock;
        f.transientUsed = 0;
    }

    BufferDesc desc;
    desc.size = std::max(size, kTransientBlockBytes);
    desc.usage = BufferUsage::vertex | BufferUsage::index | BufferUsage::uniform | BufferUsage::storage |
                 BufferUsage::indirect;
    desc.memory = Memory::upload;
    desc.name = "transient block";
    const Buffer block = createBuffer(desc);
    if (!block)
        return TransientAllocation();
    f.transientBlocks.push_back(block);
    f.transientUniforms.push_back(d.addUniformBlock(d.buffers.get(block)->buffer, desc.size));
    f.transientBlock = f.transientBlocks.size() - 1;
    if (f.transientBlocks.size() > 1)
        logf("transient: frame slot %u grows to %zu blocks (%llu bytes this frame)", d.frameIndex,
             f.transientBlocks.size(), static_cast<unsigned long long>(f.transientBytes + size));
    return take(f.transientBlock, 0);
}

} // namespace gfx
} // namespace rendvk
