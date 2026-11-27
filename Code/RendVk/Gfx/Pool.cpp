// rend-rewrite M2.4: the geometry pool (Device.h: allocate, free).
//
// A few large gpu buffers, each a storage buffer in the bindless table that can also be bound as
// index or vertex data. Ranges are cut best-fit from a block's free list and given back through the
// garbage list, so their bytes are reused only after the GPU has finished every submission that may
// read them. Blocks are made as needed; a block that becomes empty is destroyed unless it is the
// only empty one, which is kept for the next map's geometry.
#include "DeviceImpl.h"

#include <algorithm>

namespace rendvk {
namespace gfx {

namespace {

constexpr uint64_t kPoolBlockBytes = 64ull << 20;
// The storage-buffer range every Vulkan GPU offers (maxStorageBufferRange is at least 2^27), so a
// shader can reach every byte of a block through its table entry.
constexpr uint64_t kPoolMaxRangeBytes = 128ull << 20;
constexpr uint32_t kPoolMinAlignment = 16;
constexpr uint32_t kPoolMaxAlignment = 256;

uint64_t alignUp(uint64_t value, uint64_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

double megabytes(uint64_t bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

} // namespace

PoolBlock* Device::Impl::poolBlock(Buffer buffer)
{
    for (PoolBlock& b : poolBlocks)
        if (b.buffer.index == buffer.index && b.buffer.generation == buffer.generation)
            return &b;
    return nullptr;
}

PoolRange Device::allocate(uint64_t size, uint32_t alignment)
{
    Impl& d = *impl_;
    if (size == 0 || size > kPoolMaxRangeBytes || alignment > kPoolMaxAlignment || (alignment & (alignment - 1)) != 0)
    {
        logf("pool: %llu bytes at alignment %u refused", static_cast<unsigned long long>(size), alignment);
        return PoolRange();
    }
    alignment = std::max(alignment, kPoolMinAlignment);
    const uint64_t bytes = alignUp(size, kPoolMinAlignment);

    // Best fit over every block: the smallest free range the aligned bytes fit in.
    PoolBlock* best = nullptr;
    std::map<uint64_t, uint64_t>::iterator bestRange;
    for (PoolBlock& b : d.poolBlocks)
        for (auto it = b.free.begin(); it != b.free.end(); ++it)
        {
            const uint64_t at = alignUp(it->first, alignment);
            if (at + bytes > it->first + it->second)
                continue;
            if (!best || it->second < bestRange->second)
            {
                best = &b;
                bestRange = it;
            }
        }

    if (!best)
    {
        BufferDesc desc;
        desc.size = std::max(bytes, kPoolBlockBytes);
        desc.usage = BufferUsage::storage | BufferUsage::index | BufferUsage::vertex;
        desc.memory = Memory::gpu;
        desc.name = "geometry pool block";
        const Buffer buffer = createBuffer(desc);
        if (!buffer)
        {
            logf("pool: no block for %llu bytes", static_cast<unsigned long long>(size));
            return PoolRange();
        }
        PoolBlock b;
        b.buffer = buffer;
        b.descriptor = descriptor(buffer);
        b.size = desc.size;
        b.free.emplace(0, desc.size);
        d.poolBlocks.push_back(std::move(b));
        best = &d.poolBlocks.back();
        bestRange = best->free.begin();
        uint64_t total = 0;
        for (const PoolBlock& p : d.poolBlocks)
            total += p.size;
        logf("pool: block of %.1f MB made (%zu blocks, %.1f MB)", megabytes(desc.size), d.poolBlocks.size(),
             megabytes(total));
    }

    // Split the free range: the alignment gap before and the rest after stay free.
    const uint64_t start = bestRange->first;
    const uint64_t length = bestRange->second;
    const uint64_t at = alignUp(start, alignment);
    best->free.erase(bestRange);
    if (at > start)
        best->free.emplace(start, at - start);
    if (at + bytes < start + length)
        best->free.emplace(at + bytes, start + length - (at + bytes));
    best->used.emplace(at, bytes);
    best->usedBytes += bytes;
    ++d.poolRanges;
    d.poolUsedBytes += bytes;
    d.poolPeakBytes = std::max(d.poolPeakBytes, d.poolUsedBytes);

    PoolRange r;
    r.buffer = best->buffer;
    r.descriptor = best->descriptor;
    r.offset = at;
    r.size = size;
    return r;
}

void Device::free(const PoolRange& range)
{
    Impl& d = *impl_;
    if (!range)
        return;
    PoolBlock* b = d.poolBlock(range.buffer);
    auto it = b ? b->used.find(range.offset) : std::map<uint64_t, uint64_t>::iterator();
    if (!b || it == b->used.end() || it->second != alignUp(range.size, kPoolMinAlignment))
    {
        logf("pool: free of a range that is not allocated (block %u/%u, offset %llu, %llu bytes) ignored",
             range.buffer.index, range.buffer.generation, static_cast<unsigned long long>(range.offset),
             static_cast<unsigned long long>(range.size));
        return;
    }
    Garbage g;
    g.serial = d.lastUseSerial();
    g.poolBlock = range.buffer;
    g.poolOffset = it->first;
    g.poolBytes = it->second;
    b->used.erase(it);
    --d.poolRanges;
    d.garbage.push_back(g);
    d.collect();
}

bool Device::upload(const PoolRange& range, uint64_t offset, const void* data, uint64_t size)
{
    Impl& d = *impl_;
    PoolBlock* b = range ? d.poolBlock(range.buffer) : nullptr;
    const auto it = b ? b->used.find(range.offset) : std::map<uint64_t, uint64_t>::iterator();
    if (!b || it == b->used.end() || offset > range.size || size > range.size - offset)
    {
        logf("pool: upload of %llu bytes at %llu into a range of %llu bytes refused (not allocated, or outside "
             "it)",
             static_cast<unsigned long long>(size), static_cast<unsigned long long>(offset),
             static_cast<unsigned long long>(range.size));
        return false;
    }
    return upload(range.buffer, range.offset + offset, data, size);
}

void Device::Impl::returnPoolRange(Buffer block, uint64_t offset, uint64_t bytes)
{
    PoolBlock* b = tearingDown ? nullptr : poolBlock(block);
    if (!b)
        return;  // the pool was destroyed with the device
    b->usedBytes -= bytes;
    poolUsedBytes -= bytes;

    // Merge with the free neighbours.
    auto next = b->free.lower_bound(offset);
    if (next != b->free.end() && offset + bytes == next->first)
    {
        bytes += next->second;
        next = b->free.erase(next);
    }
    if (next != b->free.begin())
    {
        const auto prev = std::prev(next);
        if (prev->first + prev->second == offset)
        {
            offset = prev->first;
            bytes += prev->second;
            b->free.erase(prev);
        }
    }
    b->free.emplace(offset, bytes);
    if (b->usedBytes != 0)
        return;

    // The block is empty. Keep it if it is a default-size block and the only empty one.
    const bool defaultSize = b->size == kPoolBlockBytes;
    const bool otherEmpty = std::any_of(poolBlocks.begin(), poolBlocks.end(), [b](const PoolBlock& p) {
        return &p != b && p.usedBytes == 0 && p.size == kPoolBlockBytes;
    });
    if (defaultSize && !otherEmpty)
        return;
    const uint64_t size = b->size;
    retire(b->buffer);  // no range of it is in use, and every freed one has passed the GPU
    poolBlocks.erase(poolBlocks.begin() + (b - poolBlocks.data()));
    uint64_t total = 0;
    for (const PoolBlock& p : poolBlocks)
        total += p.size;
    logf("pool: empty block of %.1f MB released (%zu blocks, %.1f MB)", megabytes(size), poolBlocks.size(),
         megabytes(total));
}

void Device::Impl::destroyPool()
{
    if (poolRanges)
        logf("pool: %u ranges (%.1f MB) still allocated at device destruction", poolRanges,
             megabytes(poolUsedBytes));
    logf("pool: device destroyed with %zu blocks; at most %.1f MB allocated after the start-up check",
         poolBlocks.size(), megabytes(poolPeakBytes));
    for (const PoolBlock& b : poolBlocks)
        retire(b.buffer);
    poolBlocks.clear();
    poolRanges = 0;
    poolUsedBytes = 0;
}

PoolStats Device::poolStats() const
{
    const Impl& d = *impl_;
    PoolStats s;
    s.blocks = static_cast<uint32_t>(d.poolBlocks.size());
    for (const PoolBlock& b : d.poolBlocks)
        s.blockBytes += b.size;
    s.ranges = d.poolRanges;
    s.usedBytes = d.poolUsedBytes;
    s.peakBytes = d.poolPeakBytes;
    return s;
}

} // namespace gfx
} // namespace rendvk
