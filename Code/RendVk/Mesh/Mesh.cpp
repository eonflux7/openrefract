// rend-rewrite M2.6: mesh geometry in the device's geometry pool (Mesh.h).
#include "Mesh.h"
#include "../D3D9Off/Bridge.h"
#include "../Gfx/Device.h"

#include <cstdio>

namespace rendvk {
namespace mesh {

namespace {

uint32_t g_templates = 0;
uint64_t g_vertexBytes = 0;
uint64_t g_indexBytes = 0;
char g_line[256];

} // namespace

bool Stream::add(Usage usage, uint8_t index, gfx::VertexElement type, uint8_t offset)
{
    if (elementCount >= kMaxElements)
        return false;
    Element& e = elements[elementCount++];
    e.usage = usage;
    e.index = index;
    e.type = type;
    e.offset = offset;
    return true;
}

void place(Stream& stream, uint64_t& size, uint32_t count, uint32_t stride)
{
    stream.offset = 0;
    stream.stride = 0;
    if (!stride || !count)
        return;
    size = (size + 15u) & ~uint64_t(15u);
    stream.offset = static_cast<uint32_t>(size);
    stream.stride = stride;
    size += uint64_t(count) * stride;
}

gfx::PoolRange upload(const void* data, uint64_t size, const char* name)
{
    gfx::Device* const device = bridge::device();
    if (!device)
    {
        std::fprintf(stderr, "[rend-vk] mesh %s: no device, no geometry loaded\n", name);
        return gfx::PoolRange();
    }
    gfx::PoolRange range = device->allocate(size, 16);
    if (!range)
    {
        std::fprintf(stderr, "[rend-vk] mesh %s: the pool refused %llu bytes, no geometry loaded\n", name,
                     static_cast<unsigned long long>(size));
        return range;
    }
    if (!device->upload(range, 0, data, size))
    {
        device->free(range);
        std::fprintf(stderr, "[rend-vk] mesh %s: the upload failed, no geometry loaded\n", name);
        return gfx::PoolRange();
    }
    return range;
}

void logNotLoaded(const char* name, const char* why)
{
    std::fprintf(stderr, "[rend-vk] mesh %s: %s, no geometry loaded\n", name, why);
}

void release(Geometry& geometry)
{
    if (gfx::Device* const device = bridge::device())
    {
        device->free(geometry.vertices);
        device->free(geometry.indices);
    }
    geometry = Geometry();
}

void countLoad(uint64_t vertexBytes, uint64_t indexBytes)
{
    ++g_templates;
    g_vertexBytes += vertexBytes;
    g_indexBytes += indexBytes;
}

const char* totalsLine()
{
    gfx::PoolStats pool;
    if (gfx::Device* const device = bridge::device())
        pool = device->poolStats();
    const double mb = 1024.0 * 1024.0;
    std::snprintf(g_line, sizeof g_line,
                  "totals %u templates, %.1f MB vertices, %.1f MB indices; pool %u blocks, %u ranges, "
                  "%.1f MB used, %.1f MB peak",
                  g_templates, static_cast<double>(g_vertexBytes) / mb, static_cast<double>(g_indexBytes) / mb,
                  pool.blocks, pool.ranges, static_cast<double>(pool.usedBytes) / mb,
                  static_cast<double>(pool.peakBytes) / mb);
    return g_line;
}

} // namespace mesh
} // namespace rendvk
