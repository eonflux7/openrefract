// rend-rewrite M2.7, M3.5: the world's draw queue; see Queue.h.
#include "Queue.h"

#include "../D3D9Off/Bridge.h"
#include "../Material/Standard.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rendvk {
namespace queue {

namespace {

// The records Shaders/meshscene.slang reads; every field is a 16-byte row.

// One vertex attribute: byte offset of vertex 0's element from the start of the vertex buffer,
// stride, element type (gfx::VertexElement). A stride of 0 reads element type `unused`.
struct AttributeRecord
{
    uint32_t offset;
    uint32_t stride;
    uint32_t type;
    uint32_t pad;
};

constexpr int kTexcoordSets = 8;

struct GeometryRecord
{
    uint32_t buffer;    // the vertex range's block, as a bindless buffer index
    uint32_t pad[3];
    float scale[4];     // position x, y, z, texture coordinates
    AttributeRecord position;
    AttributeRecord normal;
    AttributeRecord tangent;
    AttributeRecord texcoord[kTexcoordSets];
};
static_assert(sizeof(GeometryRecord) == 208, "GeometryRecord matches meshscene.slang");

// The columns of an affine world matrix: world component j is dot(float4(p, 1), column[j]).
struct TransformRecord
{
    float column[3][4];
};

struct DrawRecord
{
    uint32_t geometry;
    uint32_t transform;
    uint32_t material;        // the instance's row address in the material buffer
    uint32_t bakedTexture;    // bindless 2D texture index; 0 for none
    float opacity;
    uint32_t bakedSet;        // texture coordinate set
    uint32_t bakedChannels;   // occlusion, shadow, light channel in bits 0-7, 8-15, 16-23; 0xFF none
    uint32_t pad;
    float bakedTransform[4];  // uv * xy + zw
    float bakedLight[4];      // rgb: lux per unit of the light channel
};
static_assert(sizeof(DrawRecord) == 64, "DrawRecord matches meshscene.slang");

// Shaders/meshscene.slang, MeshPush.
struct Push
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t tableBuffer;
    uint32_t geometryOffset;
    uint32_t transformOffset;
    uint32_t drawOffset;
    uint32_t draw;
    uint32_t materialBuffer;
};
static_assert(sizeof(Push) == 32, "Push matches meshscene.slang");

// A queued draw with its records' indices.
struct Item
{
    const mesh::Geometry* geometry;
    uint32_t geometryIndex;
    uint32_t transform;
    uint32_t material;  // row address
    gfx::Pipeline pipeline;
    uint32_t firstIndex;
    uint32_t indexCount;
    int32_t vertexOffset;
    float opacity;
    float distance;
    Baked baked;
};

struct State
{
    std::unordered_map<const float*, uint32_t> transformIndex;
    std::vector<TransformRecord> transforms;
    std::unordered_map<const mesh::Geometry*, uint32_t> geometryIndex;
    std::vector<const mesh::Geometry*> geometries;
    std::vector<Item> items[2];  // by Bucket

    std::vector<std::pair<const char*, double>> walkTimes;
};

State& state()
{
    static State s;
    return s;
}

void logOnce(bool& logged, const char* what)
{
    if (logged)
        return;
    logged = true;
    std::fprintf(stderr, "[rend-vk] queue: %s (logged once)\n", what);
    std::fflush(stderr);
}

AttributeRecord attribute(const mesh::Geometry& g, mesh::Usage usage, uint8_t index)
{
    AttributeRecord a{0, 0, static_cast<uint32_t>(gfx::VertexElement::unused), 0};
    for (const mesh::Stream& s : g.streams)
    {
        if (!s.stride)
            continue;
        for (uint8_t e = 0; e < s.elementCount; ++e)
            if (s.elements[e].usage == usage && s.elements[e].index == index)
            {
                a.offset = static_cast<uint32_t>(g.vertices.offset) + s.offset + s.elements[e].offset;
                a.stride = s.stride;
                a.type = static_cast<uint32_t>(s.elements[e].type);
                return a;
            }
    }
    return a;
}

GeometryRecord geometryRecord(const mesh::Geometry& g)
{
    GeometryRecord r{};
    r.buffer = g.vertices.descriptor;
    r.scale[0] = g.positionScale[0];
    r.scale[1] = g.positionScale[1];
    r.scale[2] = g.positionScale[2];
    r.scale[3] = g.texcoordScale;
    r.position = attribute(g, mesh::Usage::position, 0);
    r.normal = attribute(g, mesh::Usage::normal, 0);
    r.tangent = attribute(g, mesh::Usage::tangent, 0);
    for (int i = 0; i < kTexcoordSets; ++i)
        r.texcoord[i] = attribute(g, mesh::Usage::texcoord, static_cast<uint8_t>(i));
    return r;
}

// Bytes reserved for `count` records of `size` bytes at the end of a table being planned, 16-byte
// aligned.
uint32_t place(uint64_t& size, size_t count, size_t recordSize)
{
    size = (size + 15u) & ~uint64_t(15u);
    const uint32_t offset = static_cast<uint32_t>(size);
    size += uint64_t(count) * recordSize;
    return offset;
}

} // namespace

void beginFrame()
{
    State& s = state();
    s.transformIndex.clear();
    s.transforms.clear();
    s.geometryIndex.clear();
    s.geometries.clear();
    s.items[0].clear();
    s.items[1].clear();
}

void add(const Draw& draw)
{
    State& s = state();
    if (!draw.geometry || !draw.geometry->indices || !draw.geometry->vertices || !draw.indexCount ||
        !draw.transform)
        return;
    const uint32_t address = material::address(draw.material);
    if (address == ~0u)
        return;
    material::State pipelineState = material::state(draw.material);
    if (draw.bucket == Bucket::transparent)
        pipelineState.alpha = material::AlphaMode::blended;
    const gfx::Pipeline pipeline =
        material::pipeline(material::model(draw.material), scene::kMaterialPass, pipelineState);
    if (!pipeline)
        return;

    uint32_t transform;
    {
        const auto inserted =
            s.transformIndex.emplace(draw.transform, static_cast<uint32_t>(s.transforms.size()));
        if (inserted.second)
        {
            TransformRecord t;
            const float* m = draw.transform;
            for (int j = 0; j < 3; ++j)
                for (int i = 0; i < 4; ++i)
                    t.column[j][i] = m[i * 4 + j];
            s.transforms.push_back(t);
        }
        transform = inserted.first->second;
    }
    uint32_t geometry;
    {
        const auto inserted =
            s.geometryIndex.emplace(draw.geometry, static_cast<uint32_t>(s.geometries.size()));
        if (inserted.second)
            s.geometries.push_back(draw.geometry);
        geometry = inserted.first->second;
    }

    Item item;
    item.geometry = draw.geometry;
    item.geometryIndex = geometry;
    item.transform = transform;
    item.material = address;
    item.pipeline = pipeline;
    item.firstIndex = draw.firstIndex;
    item.indexCount = draw.indexCount;
    item.vertexOffset = draw.vertexOffset;
    item.opacity = draw.opacity;
    item.distance = draw.distance;
    item.baked = draw.baked;
    if (item.baked.texcoordSet >= kTexcoordSets)
        item.baked.texture = gfx::Texture();
    s.items[draw.bucket == Bucket::transparent ? 1 : 0].push_back(item);
}

void flush(gfx::CommandList& cmd, Bucket bucket)
{
    State& s = state();
    std::vector<Item>& items = s.items[bucket == Bucket::transparent ? 1 : 0];
    if (items.empty())
        return;
    gfx::Device* const device = bridge::device();
    if (!device)
    {
        static bool logged = false;
        logOnce(logged, "no device; queued draws are dropped");
        items.clear();
        return;
    }

    if (bucket == Bucket::transparent)
        std::stable_sort(items.begin(), items.end(),
                         [](const Item& a, const Item& b) { return a.distance > b.distance; });
    else
        std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
            if (a.pipeline.index != b.pipeline.index)
                return a.pipeline.index < b.pipeline.index;
            if (a.material != b.material)
                return a.material < b.material;
            if (a.geometryIndex != b.geometryIndex)
                return a.geometryIndex < b.geometryIndex;
            return a.transform < b.transform;
        });

    // The frame's records so far and this bucket's draw records, in one transient allocation.
    uint64_t size = 0;
    const uint32_t geometryOffset = place(size, s.geometries.size(), sizeof(GeometryRecord));
    const uint32_t transformOffset = place(size, s.transforms.size(), sizeof(TransformRecord));
    const uint32_t drawOffset = place(size, items.size(), sizeof(DrawRecord));
    const gfx::TransientAllocation table = device->transient(size, 256);
    if (!table)
    {
        items.clear();
        return;  // logged by the graphics layer
    }
    char* const base = static_cast<char*>(table.data);
    {
        GeometryRecord* out = reinterpret_cast<GeometryRecord*>(base + geometryOffset);
        for (const mesh::Geometry* g : s.geometries)
            *out++ = geometryRecord(*g);
        std::memcpy(base + transformOffset, s.transforms.data(), s.transforms.size() * sizeof(TransformRecord));
        DrawRecord* d = reinterpret_cast<DrawRecord*>(base + drawOffset);
        for (const Item& item : items)
        {
            DrawRecord r{};
            r.geometry = item.geometryIndex;
            r.transform = item.transform;
            r.material = item.material;
            r.opacity = item.opacity;
            const Baked& b = item.baked;
            r.bakedTexture = device->descriptor(b.texture);
            r.bakedSet = b.texcoordSet;
            r.bakedChannels = uint32_t(b.occlusionChannel) | uint32_t(b.shadowChannel) << 8 |
                              uint32_t(b.lightChannel) << 16;
            std::memcpy(r.bakedTransform, b.uvTransform, sizeof(r.bakedTransform));
            r.bakedLight[0] = b.light[0];
            r.bakedLight[1] = b.light[1];
            r.bakedLight[2] = b.light[2];
            *d++ = r;
        }
    }

    const scene::FrameRef frame = scene::frame();
    Push push{frame.buffer,
              frame.offset,
              device->descriptor(table.buffer),
              static_cast<uint32_t>(table.offset) + geometryOffset,
              static_cast<uint32_t>(table.offset) + transformOffset,
              static_cast<uint32_t>(table.offset) + drawOffset,
              0,
              material::buffer()};
    uint32_t pipeline = 0;
    const mesh::Geometry* bound = nullptr;
    for (uint32_t i = 0; i < items.size(); ++i)
    {
        const Item& item = items[i];
        if (item.pipeline.index != pipeline)
        {
            pipeline = item.pipeline.index;
            cmd.setPipeline(item.pipeline);
        }
        if (item.geometry != bound)
        {
            bound = item.geometry;
            cmd.setIndexBuffer(bound->indices.buffer, bound->indices.offset, gfx::IndexType::uint16);
        }
        push.draw = i;
        cmd.pushConstants(&push, sizeof(push));
        cmd.drawIndexed(item.indexCount, 1, item.firstIndex, item.vertexOffset);
    }
    items.clear();
}

void endFrame()
{
    State& s = state();
    s.items[0].clear();
    s.items[1].clear();
    gfx::Device* const device = bridge::device();
    for (const auto& w : s.walkTimes)
        if (device)
            device->addCpuTime(w.first, w.second);
    s.walkTimes.clear();
}

void addWalkTime(const char* name, double ms)
{
    State& s = state();
    for (auto& w : s.walkTimes)
        if (w.first == name)
        {
            w.second += ms;
            return;
        }
    s.walkTimes.emplace_back(name, ms);
}

void prepare()
{
    // Entries outlive a device's release; material::prepare remakes their pipelines.
    static bool added = false;
    if (added)
        return;
    added = true;
    material::PassEntry entry;
    entry.pass = scene::kMaterialPass;
    entry.module = "standardscene";
    material::addEntry(material::standard::model(), entry);
}

} // namespace queue
} // namespace rendvk
