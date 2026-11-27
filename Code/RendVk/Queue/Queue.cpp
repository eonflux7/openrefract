// rend-rewrite M2.7, M2.8: the world's draw queue and material records; see Queue.h.
#include "Queue.h"

#include "../D3D9Off/Bridge.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rendvk {
namespace queue {

namespace {

// The records Shaders/mesh.slang reads; every field is a 16-byte row.

// One vertex attribute: byte offset of vertex 0's element from the start of the vertex buffer,
// stride, element type (gfx::VertexElement). A stride of 0 reads element type `unused`.
struct AttributeRecord
{
    uint32_t offset;
    uint32_t stride;
    uint32_t type;
    uint32_t pad;
};

constexpr int kTexcoordSets = 6;

struct GeometryRecord
{
    uint32_t buffer;    // the vertex range's block, as a bindless buffer index
    uint32_t pad[3];
    float scale[4];     // position x, y, z, texture coordinates
    AttributeRecord position;
    AttributeRecord normal;
    AttributeRecord texcoord[kTexcoordSets];
};
static_assert(sizeof(GeometryRecord) == 160, "GeometryRecord matches mesh.slang");

struct MaterialRecord
{
    uint32_t features;
    uint32_t sampler;
    float alphaRef;
    uint32_t lighting;     // Lighting
    uint32_t textures[4];  // bindless 2D texture indices by Layer
    uint32_t texcoord[4];  // texture coordinate set by Layer
};
static_assert(sizeof(MaterialRecord) == 48, "MaterialRecord matches mesh.slang");

// The columns of an affine world matrix: world component j is dot(float4(p, 1), column[j]).
struct TransformRecord
{
    float column[3][4];
};

struct DrawRecord
{
    uint32_t geometry;
    uint32_t material;
    uint32_t transform;
    float opacity;
    uint32_t lightmap;        // bindless 2D texture index; 0 (the placeholder) for none
    uint32_t lightmapSet;     // texture coordinate set
    float lightScale;
    uint32_t pad;
    float lightmapOffset[4];  // uv * xy + zw
};
static_assert(sizeof(DrawRecord) == 48, "DrawRecord matches mesh.slang");

// Shaders/mesh.slang, Push.
struct Push
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t tableBuffer;
    uint32_t geometryOffset;
    uint32_t materialOffset;
    uint32_t transformOffset;
    uint32_t drawOffset;
    uint32_t draw;
};

// A queued draw with its records' indices.
struct Item
{
    const mesh::Geometry* geometry;
    uint32_t geometryIndex;
    uint32_t material;
    uint32_t transform;
    uint32_t firstIndex;
    uint32_t indexCount;
    int32_t vertexOffset;
    float opacity;
    float distance;
    uint8_t pipeline;  // pipelineIndex()
    uint8_t lightmapSet;
    gfx::Texture lightmap;
    float lightScale;
    float lightmapOffset[4];
};

struct PairHash
{
    size_t operator()(const std::pair<const void*, uint32_t>& p) const
    {
        return std::hash<const void*>()(p.first) ^ (size_t(p.second) * 0x9E3779B97F4A7C15ull);
    }
};

struct State
{
    bool prepared = false;
    gfx::Pipeline pipelines[8];  // pipelineIndex()
    uint32_t sampler = 0;

    std::unordered_map<std::pair<const void*, uint32_t>, uint32_t, PairHash> materialIndex;
    std::vector<Material> materials;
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

// Pipelines by bucket, face culling and topology.
uint8_t pipelineIndex(Bucket bucket, bool twoSided, bool strip)
{
    return static_cast<uint8_t>((bucket == Bucket::transparent ? 4 : 0) | (twoSided ? 2 : 0) | (strip ? 1 : 0));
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
    for (int i = 0; i < kTexcoordSets; ++i)
        r.texcoord[i] = attribute(g, mesh::Usage::texcoord, static_cast<uint8_t>(i));
    return r;
}

MaterialRecord materialRecord(gfx::Device& device, const Material& m, uint32_t sampler)
{
    MaterialRecord r{};
    r.features = m.features;
    r.sampler = sampler;
    r.alphaRef = m.alphaRef;
    r.lighting = static_cast<uint32_t>(m.lighting);
    for (int i = 0; i < kLayerCount; ++i)
    {
        r.textures[i] = device.descriptor(m.textures[i]);
        r.texcoord[i] = m.texcoord[i] < kTexcoordSets ? m.texcoord[i] : 0;
    }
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
    s.materialIndex.clear();
    s.materials.clear();
    s.transformIndex.clear();
    s.transforms.clear();
    s.geometryIndex.clear();
    s.geometries.clear();
    s.items[0].clear();
    s.items[1].clear();
}

uint32_t findMaterial(const void* owner, uint32_t variant)
{
    State& s = state();
    const auto it = s.materialIndex.find(std::make_pair(owner, variant));
    return it == s.materialIndex.end() ? kNoMaterial : it->second;
}

uint32_t addMaterial(const void* owner, uint32_t variant, const Material& material)
{
    State& s = state();
    const auto inserted =
        s.materialIndex.emplace(std::make_pair(owner, variant), static_cast<uint32_t>(s.materials.size()));
    if (inserted.second)
        s.materials.push_back(material);
    return inserted.first->second;
}

void add(const Draw& draw)
{
    State& s = state();
    if (!draw.geometry || !draw.geometry->indices || !draw.geometry->vertices || !draw.indexCount ||
        !draw.transform || draw.material >= s.materials.size())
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
    item.material = draw.material;
    item.transform = transform;
    item.firstIndex = draw.firstIndex;
    item.indexCount = draw.indexCount;
    item.vertexOffset = draw.vertexOffset;
    item.opacity = draw.opacity;
    item.distance = draw.distance;
    item.pipeline = pipelineIndex(draw.bucket, (s.materials[draw.material].features & featureTwoSided) != 0,
                                  draw.strip);
    item.lightmapSet = draw.lightmapSet < kTexcoordSets ? draw.lightmapSet : 0;
    item.lightmap = draw.lightmapSet < kTexcoordSets ? draw.lightmap : gfx::Texture{};
    item.lightScale = draw.lightScale;
    std::memcpy(item.lightmapOffset, draw.lightmapOffset, sizeof(item.lightmapOffset));
    s.items[draw.bucket == Bucket::transparent ? 1 : 0].push_back(item);
}

void flush(gfx::CommandList& cmd, Bucket bucket)
{
    State& s = state();
    std::vector<Item>& items = s.items[bucket == Bucket::transparent ? 1 : 0];
    if (items.empty())
        return;
    gfx::Device* const device = bridge::device();
    if (!device || !s.prepared)
    {
        static bool logged = false;
        logOnce(logged, "no device or no pipelines; queued draws are dropped");
        items.clear();
        return;
    }

    if (bucket == Bucket::transparent)
        std::stable_sort(items.begin(), items.end(),
                         [](const Item& a, const Item& b) { return a.distance > b.distance; });
    else
        std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
            if (a.pipeline != b.pipeline)
                return a.pipeline < b.pipeline;
            if (a.material != b.material)
                return a.material < b.material;
            if (a.geometryIndex != b.geometryIndex)
                return a.geometryIndex < b.geometryIndex;
            return a.transform < b.transform;
        });

    // The frame's records so far and this bucket's draw records, in one transient allocation.
    uint64_t size = 0;
    const uint32_t geometryOffset = place(size, s.geometries.size(), sizeof(GeometryRecord));
    const uint32_t materialOffset = place(size, s.materials.size(), sizeof(MaterialRecord));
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
        MaterialRecord* m = reinterpret_cast<MaterialRecord*>(base + materialOffset);
        for (const Material& material : s.materials)
            *m++ = materialRecord(*device, material, s.sampler);
        std::memcpy(base + transformOffset, s.transforms.data(), s.transforms.size() * sizeof(TransformRecord));
        DrawRecord* d = reinterpret_cast<DrawRecord*>(base + drawOffset);
        for (const Item& item : items)
        {
            DrawRecord r{item.geometryIndex, item.material, item.transform, item.opacity,
                         device->descriptor(item.lightmap), item.lightmapSet, item.lightScale, 0, {}};
            std::memcpy(r.lightmapOffset, item.lightmapOffset, sizeof(r.lightmapOffset));
            *d++ = r;
        }
    }

    const scene::FrameRef frame = scene::frame();
    Push push{frame.buffer, frame.offset, device->descriptor(table.buffer),
              static_cast<uint32_t>(table.offset) + geometryOffset, static_cast<uint32_t>(table.offset) + materialOffset,
              static_cast<uint32_t>(table.offset) + transformOffset, static_cast<uint32_t>(table.offset) + drawOffset, 0};
    int pipeline = -1;
    const mesh::Geometry* bound = nullptr;
    for (uint32_t i = 0; i < items.size(); ++i)
    {
        const Item& item = items[i];
        if (item.pipeline != pipeline)
        {
            pipeline = item.pipeline;
            cmd.setPipeline(s.pipelines[pipeline]);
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
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.prepared || !device)
        return;
    s.prepared = true;

    gfx::SamplerDesc sampler;  // linear, wrapping, as the retail mesh samplers
    sampler.maxAnisotropy = 8;
    s.sampler = device->sampler(sampler);

    static const char* const kNames[8] = {
        "mesh opaque",      "mesh opaque strip",      "mesh opaque two-sided",      "mesh opaque two-sided strip",
        "mesh transparent", "mesh transparent strip", "mesh transparent two-sided", "mesh transparent two-sided strip",
    };
    for (int i = 0; i < 8; ++i)
    {
        const bool transparent = (i & 4) != 0;
        gfx::PipelineDesc pd;
        pd.name = kNames[i];
        pd.module = "mesh";
        pd.topology = (i & 1) ? gfx::Topology::triangleStrip : gfx::Topology::triangleList;
        // D3D9's default: counter-clockwise faces are culled. The scene's clip space puts vertices
        // where D3D9's does, so the winding is D3D9's.
        pd.cull = (i & 2) ? gfx::CullMode::none : gfx::CullMode::back;
        pd.frontFace = gfx::FrontFace::clockwise;
        pd.colourCount = 1;
        pd.colourFormats[0] = scene::kColourFormat;
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = true;
        pd.depthStencil.depthWrite = !transparent;
        pd.depthStencil.depthCompare = scene::kDepthCompare;
        if (transparent)
        {
            pd.blend[0].enable = true;
            pd.blend[0].srcColour = pd.blend[0].srcAlpha = gfx::BlendFactor::srcAlpha;
            pd.blend[0].dstColour = pd.blend[0].dstAlpha = gfx::BlendFactor::invSrcAlpha;
        }
        s.pipelines[i] = device->createPipeline(pd);
    }
}

} // namespace queue
} // namespace rendvk
