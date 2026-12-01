// rend-rewrite M2.6: mesh geometry in the device's geometry pool (Mesh.h).
#include "Mesh.h"
#include "../D3D9Off/Bridge.h"
#include "../Gfx/Device.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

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

bool derive(const Geometry& source, const void* bytes, uint32_t sourceCount, const uint32_t* sources,
            const float* positions, uint32_t count, const uint16_t* indices, uint32_t indexCount, const char* name,
            Geometry& out)
{
    out = Geometry();
    if (!bytes || !sources || !positions || !count || !indices || !indexCount)
    {
        std::fprintf(stderr, "[rend-vk] mesh %s: nothing to derive\n", name);
        return false;
    }
    // The position element.
    int positionStream = -1;
    const Element* position = nullptr;
    for (int i = 0; i < Geometry::kMaxStreams && !position; ++i)
        for (uint8_t e = 0; e < source.streams[i].elementCount; ++e)
            if (source.streams[i].stride && source.streams[i].elements[e].usage == Usage::position)
            {
                positionStream = i;
                position = &source.streams[i].elements[e];
                break;
            }
    if (!position || (position->type != gfx::VertexElement::short4 && position->type != gfx::VertexElement::float3))
    {
        std::fprintf(stderr, "[rend-vk] mesh %s: not derived, its positions are not short4 or float3\n", name);
        return false;
    }
    for (uint32_t i = 0; i < count; ++i)
        if (sources[i] >= sourceCount)
        {
            std::fprintf(stderr, "[rend-vk] mesh %s: not derived, a vertex past the source's\n", name);
            return false;
        }

    uint64_t size = 0;
    for (int i = 0; i < Geometry::kMaxStreams; ++i)
    {
        out.streams[i] = source.streams[i];
        place(out.streams[i], size, count, source.streams[i].stride);
    }
    std::vector<char> staging(static_cast<size_t>(size));
    const char* const from = static_cast<const char*>(bytes);
    for (int i = 0; i < Geometry::kMaxStreams; ++i)
    {
        const Stream& in = source.streams[i];
        const Stream& st = out.streams[i];
        if (!st.stride)
            continue;
        for (uint32_t v = 0; v < count; ++v)
            std::memcpy(&staging[st.offset + size_t(v) * st.stride], from + in.offset + size_t(sources[v]) * in.stride,
                        st.stride);
    }
    out.texcoordScale = source.texcoordScale;
    const Stream& ps = out.streams[positionStream];
    if (position->type == gfx::VertexElement::float3)
    {
        for (uint32_t v = 0; v < count; ++v)
            for (int k = 0; k < 3; ++k)
            {
                const float value = positions[3 * v + k] / source.positionScale[k];
                std::memcpy(&staging[ps.offset + size_t(v) * ps.stride + position->offset + 4 * k], &value, 4);
            }
        for (int k = 0; k < 3; ++k)
            out.positionScale[k] = source.positionScale[k];
    }
    else
    {
        float extent[3] = {1e-6f, 1e-6f, 1e-6f};
        for (uint32_t v = 0; v < count; ++v)
            for (int k = 0; k < 3; ++k)
                extent[k] = std::max(extent[k], std::fabs(positions[3 * v + k]));
        for (int k = 0; k < 3; ++k)
            out.positionScale[k] = extent[k] / 32767.0f;
        for (uint32_t v = 0; v < count; ++v)
            for (int k = 0; k < 3; ++k)
            {
                const float q = std::max(-32767.0f, std::min(32767.0f, std::round(positions[3 * v + k] / out.positionScale[k])));
                const int16_t value = static_cast<int16_t>(q);
                std::memcpy(&staging[ps.offset + size_t(v) * ps.stride + position->offset + 2 * k], &value, 2);
            }
    }
    out.vertices = upload(staging.data(), size, name);
    if (out.vertices)
        out.indices = upload(indices, 2ull * indexCount, name);
    if (!out.indices)
    {
        release(out);
        return false;
    }
    out.vertexCount = count;
    out.indexCount = indexCount;
    return true;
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
