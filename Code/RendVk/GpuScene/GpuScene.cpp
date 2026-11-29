// rend-rewrite M3.6, M3.9: the GPU scene; see GpuScene.h.
#include "GpuScene.h"

#include "../D3D9Off/Bridge.h"
#include "../Material/Standard.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace rendvk {
namespace gpuscene {

namespace {

// The records Shaders/meshscene.slang and Shaders/cull.slang read; every field is a 16-byte row.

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

// A mesh's geometry.
struct MeshRecord
{
    uint32_t buffer;        // the vertex range's block, as a bindless buffer index
    uint32_t firstVariant;  // the mesh's first row in the variant table
    uint32_t indexBase;     // the first index of the mesh's index range in its block
    uint32_t pad;
    float scale[4];     // position x, y, z, texture coordinates
    AttributeRecord position;
    AttributeRecord normal;
    AttributeRecord tangent;
    AttributeRecord texcoord[kTexcoordSets];
    AttributeRecord joints;
    AttributeRecord jointWeights;
    AttributeRecord textureTransform;
};
static_assert(sizeof(MeshRecord) == 256, "MeshRecord matches meshscene.slang");

struct PartRecord
{
    uint32_t mesh;
    uint32_t material;  // the instance's row address in the material buffer
    uint32_t firstIndex;
    uint32_t indexCount;
    int32_t vertexOffset;
    uint32_t bin;       // the opaque draws' bin (State::bins), or kNoBin
    uint32_t pad[2];
};
static_assert(sizeof(PartRecord) == 32, "PartRecord matches meshscene.slang");

// A variant, with rows of the part and level tables.
struct VariantRecord
{
    uint32_t firstPart;
    uint32_t partCount;
    uint32_t firstLevel;
    uint32_t levelCount;
    float boundsMin[4];
    float boundsMax[4];
};
static_assert(sizeof(VariantRecord) == 48, "VariantRecord matches cull.slang");

struct LevelRecord
{
    uint32_t firstPart;
    uint32_t partCount;
    float error;
    uint32_t pad;
};
static_assert(sizeof(LevelRecord) == 16, "LevelRecord matches cull.slang");

// A part drawn in no opaque bin: blended, not ready or empty.
constexpr uint32_t kNoBin = 0xFFFFFFFFu;
// A mesh's bins after a release: different from every bin, so the next frame writes them again.
constexpr uint32_t kStaleBin = 0xFFFFFFFEu;

// Transforms as the columns of an affine world matrix: world component j is
// dot(float4(p, 1), column[j]).
struct InstanceRecord
{
    float transform[3][4];
    float previous[3][4];
    uint32_t mesh;
    uint32_t variant;
    uint32_t bakedTexture;    // bindless 2D texture index; 0 for none
    uint32_t bakedSet;        // texture coordinate set
    uint32_t bakedChannels;   // occlusion, shadow, light channel in bits 0-7, 8-15, 16-23; 0xFF none
    float opacity;
    uint32_t firstJoint;      // the first of the instance's rows in the data table (JointRecord)
    uint32_t jointCount;
    float bakedTransform[4];  // uv * xy + zw
    float bakedLight[4];      // rgb: lux per unit of the light channel
    uint32_t firstTextureTransform;  // rows of the data table (TextureTransformRecord)
    uint32_t textureTransformCount;
    float sunVisibility;
    float skyVisibility;
    float boundsMin[4];  // world bounds (setWorldBounds); w is 1 when they are set
    float boundsMax[4];
};
static_assert(sizeof(InstanceRecord) == 208, "InstanceRecord matches meshscene.slang and cull.slang");

// The data table holds the instances' joints and texture transforms, in runs of 16-byte rows.
struct DataRow
{
    float v[4];
};

// A joint: its transform and the one before it, as columns (InstanceRecord).
constexpr uint32_t kJointRows = 6;
// A texture transform: its two rows.
constexpr uint32_t kTextureTransformRows = 2;

// A draw: the instance and the part, read through the draw's first instance.
struct DrawRecord
{
    uint32_t instance;
    uint32_t part;
};

// Shaders/meshscene.slang, MeshPush.
struct Push
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t meshBuffer;
    uint32_t partBuffer;
    uint32_t instanceBuffer;
    uint32_t drawBuffer;
    uint32_t drawOffset;
    uint32_t materialBuffer;
    uint32_t dataBuffer;
    uint32_t pad[3];
};
static_assert(sizeof(Push) == 48, "Push matches meshscene.slang");

// Shaders/cull.slang, CullPush and CullConstants.
struct CullPush
{
    uint32_t constantsBuffer;
    uint32_t constantsOffset;
    uint32_t liveBuffer;
    uint32_t liveOffset;
    uint32_t liveCount;
    uint32_t binBuffer;
    uint32_t binOffset;
    uint32_t meshBuffer;
    uint32_t partBuffer;
    uint32_t instanceBuffer;
    uint32_t variantBuffer;
    uint32_t levelBuffer;
    uint32_t commandBuffer;
    uint32_t drawBuffer;
    uint32_t countBuffer;
    uint32_t statsOffset;
};
static_assert(sizeof(CullPush) == 64, "CullPush matches cull.slang");

struct CullConstants
{
    float planes[6][4];
    float camera[4];
    float lod[4];
};
static_assert(sizeof(CullConstants) == 128, "CullConstants matches cull.slang");

// The culling pass's statistics, as cull.slang writes them after the bins' counts.
struct GpuStats
{
    uint32_t visible;
    uint32_t draws;
    uint32_t levelDraws;
    uint32_t triangles;
    uint32_t dropped;
    uint32_t pad[3];
};
static_assert(sizeof(GpuStats) == 32, "GpuStats matches cull.slang");

// The statistics are copied into one of these readback buffers each frame and read when it comes
// round again, so the GPU has finished with it: at least as many as the device's frames in flight
// (two, Gfx/DeviceImpl.h).
constexpr uint32_t kStatsRing = 3;

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("[rend-vk] gpuscene: ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
    va_end(args);
}

// A table of records with a CPU copy and a GPU buffer. Changed rows are uploaded at flush in runs;
// a table that outgrows its buffer moves into one twice the size, filled from the copy.
template <typename Record>
struct Table
{
    const char* name;
    std::vector<Record> rows;
    std::vector<uint8_t> isDirty;
    std::vector<uint32_t> dirty;
    gfx::Buffer buffer;
    uint32_t capacity = 0;

    explicit Table(const char* n) : name(n) {}

    void resize(uint32_t count)
    {
        rows.resize(count);
        isDirty.resize(count, 0);
    }

    void mark(uint32_t row)
    {
        if (!isDirty[row])
        {
            isDirty[row] = 1;
            dirty.push_back(row);
        }
    }

    // Uploads the changes; returns the bytes uploaded.
    uint64_t flush(gfx::Device& device)
    {
        uint64_t bytes = 0;
        const uint32_t needed = static_cast<uint32_t>(rows.size());
        if (!buffer || needed > capacity)
        {
            uint32_t grown = capacity ? capacity : 256;
            while (grown < needed)
                grown *= 2;
            gfx::BufferDesc bd;
            bd.size = uint64_t(grown) * sizeof(Record);
            bd.usage = gfx::BufferUsage::storage;
            bd.memory = gfx::Memory::gpu;
            bd.name = name;
            const gfx::Buffer made = device.createBuffer(bd);
            if (!made)
                return 0;  // logged by the graphics layer; the old buffer stays
            if (!rows.empty())
            {
                device.upload(made, 0, rows.data(), uint64_t(rows.size()) * sizeof(Record));
                bytes += uint64_t(rows.size()) * sizeof(Record);
            }
            device.destroy(buffer);
            if (capacity)
                logf("%s grown to %u records (%llu KB)", name, grown,
                     static_cast<unsigned long long>(bd.size / 1024));
            buffer = made;
            capacity = grown;
            for (uint32_t r : dirty)
                isDirty[r] = 0;
            dirty.clear();
            return bytes;
        }
        if (dirty.empty())
            return 0;
        std::sort(dirty.begin(), dirty.end());
        size_t i = 0;
        while (i < dirty.size())
        {
            size_t j = i + 1;
            while (j < dirty.size() && dirty[j] == dirty[j - 1] + 1)
                ++j;
            const uint32_t first = dirty[i];
            const uint32_t count = static_cast<uint32_t>(j - i);
            device.upload(buffer, uint64_t(first) * sizeof(Record), &rows[first], uint64_t(count) * sizeof(Record));
            bytes += uint64_t(count) * sizeof(Record);
            i = j;
        }
        for (uint32_t r : dirty)
            isDirty[r] = 0;
        dirty.clear();
        return bytes;
    }

    void release(gfx::Device* device)
    {
        if (device)
            device->destroy(buffer);
        buffer = gfx::Buffer();
        capacity = 0;
        for (uint32_t r : dirty)
            isDirty[r] = 0;
        dirty.clear();
    }
};

// Free runs of table rows, by length: a removed mesh's parts, variants and levels, reused by a mesh
// with as many.
using FreeRuns = std::map<uint32_t, std::vector<uint32_t>>;

template <typename Record>
uint32_t takeRun(Table<Record>& table, FreeRuns& freeRuns, uint32_t count)
{
    if (!count)
        return 0;
    auto run = freeRuns.find(count);
    if (run != freeRuns.end() && !run->second.empty())
    {
        const uint32_t first = run->second.back();
        run->second.pop_back();
        return first;
    }
    const uint32_t first = static_cast<uint32_t>(table.rows.size());
    table.resize(first + count);
    return first;
}

void giveRun(FreeRuns& freeRuns, uint32_t first, uint32_t count)
{
    if (count)
        freeRuns[count].push_back(first);
}

struct Mesh
{
    uint32_t generation = 0;  // odd while alive
    const mesh::Geometry* geometry = nullptr;
    uint32_t firstPart = 0;
    uint32_t partCount = 0;
    uint32_t firstVariant = 0;  // rows of the variant and level tables
    uint32_t firstLevel = 0;
    // The opaque bin of each part, and for each variant the most parts any of its forms (its own
    // parts, each level) draws in each bin: what an instance can add to a bin's draws.
    std::vector<uint32_t> bins;
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> variantBins;
    bool hasBlended = false;  // a part with a blended material, drawn in the transparent bucket
    uint64_t binnedFrame = 0;
    std::vector<Part> parts;  // the parts' materials as handed over
    std::vector<Variant> variants;
    std::vector<Level> levels;
    std::vector<uint32_t> instances;  // live instances of the mesh
    std::string name;
};

struct Instance
{
    uint32_t generation = 0;  // odd while alive
    uint32_t mesh = 0;
    uint32_t slotInMesh = 0;  // index in its mesh's instances
    uint32_t variant = 0;
    float opacity = 1.0f;
    Baked baked;
    Layer layer = Layer::world;
    uint64_t touchedFrame = 0;
    uint64_t movedFrame = 0;  // the frame its transform or a joint was last set to a new value
};

// The opaque draws that share a pipeline and an index buffer, drawn with one indirect draw. Bins
// are made as pipelines and index buffers are met and kept until the device's release.
struct Bin
{
    gfx::Pipeline pipeline;
    gfx::Buffer indices;
    uint32_t capacity = 0;  // this frame: the most draws its live instances can add
    uint32_t first = 0;     // this frame: its first draw in the draw buffers
};

// A GPU buffer the culling pass writes, grown to twice its size when a frame needs more.
struct GrowBuffer
{
    const char* name;
    gfx::BufferUsage usage;
    gfx::Buffer buffer;
    uint64_t size = 0;

    bool reserve(gfx::Device& device, uint64_t needed)
    {
        if (buffer && needed <= size)
            return true;
        uint64_t grown = size ? size : 4096;
        while (grown < needed)
            grown *= 2;
        gfx::BufferDesc bd;
        bd.size = grown;
        bd.usage = usage;
        bd.memory = gfx::Memory::gpu;
        bd.name = name;
        const gfx::Buffer made = device.createBuffer(bd);
        if (!made)
            return false;  // logged by the graphics layer
        device.destroy(buffer);
        buffer = made;
        size = grown;
        return true;
    }

    void release(gfx::Device* device)
    {
        if (device)
            device->destroy(buffer);
        buffer = gfx::Buffer();
        size = 0;
    }
};

// One transparent draw of a frame: an instance's part with its pipeline.
struct Item
{
    gfx::Pipeline pipeline;
    uint32_t material;
    uint32_t mesh;
    uint32_t instance;
    uint32_t part;
    float distance;
    bool ownView = false;  // an overlayView instance's: drawn with the overlay's frame constants
};

struct State
{
    Table<MeshRecord> meshRecords{"gpuscene meshes"};
    Table<PartRecord> partRecords{"gpuscene parts"};
    Table<InstanceRecord> instanceRecords{"gpuscene instances"};
    Table<VariantRecord> variantRecords{"gpuscene variants"};
    Table<LevelRecord> levelRecords{"gpuscene levels"};
    Table<DataRow> dataRows{"gpuscene instance data"};
    FreeRuns freeData;
    std::vector<Mesh> meshes;
    std::vector<uint32_t> freeMeshes;
    FreeRuns freeParts;
    FreeRuns freeVariants;
    FreeRuns freeLevels;
    std::vector<Instance> instances;
    std::vector<uint32_t> freeInstances;
    uint32_t liveMeshes = 0;
    uint32_t liveInstances = 0;

    uint64_t frame = 1;
    bool built = false;  // the frame's buckets are built
    std::vector<uint32_t> touched;
    std::vector<uint32_t> moved;      // instances whose transform changed this frame
    std::vector<uint32_t> movedLast;  // and last frame
    std::vector<uint32_t> gpuLive;    // the touched instances the culling pass reads
    std::vector<Item> transparent;    // the transparent bucket, sorted back to front
    std::vector<Item> overlay;        // the overlay bucket: opaque, then transparent back to front

    // The opaque bins, by the pipeline and index buffer they draw with, and those with draws this
    // frame, in pipeline order.
    std::vector<Bin> bins;
    std::map<std::pair<uint32_t, std::pair<uint32_t, uint32_t>>, uint32_t> binIndex;
    std::vector<uint32_t> frameBins;
    gfx::Pipeline cullPipeline;
    GrowBuffer commands{"gpuscene draws", gfx::BufferUsage::storage | gfx::BufferUsage::indirect};
    GrowBuffer drawRecords{"gpuscene draw records", gfx::BufferUsage::storage};
    GrowBuffer counts{"gpuscene counts", gfx::BufferUsage::storage | gfx::BufferUsage::indirect};
    gfx::Buffer statsReadback[kStatsRing];
    uint64_t statsFrame[kStatsRing] = {};  // the frame each readback holds; 0 for none

    uint32_t changedTransforms = 0;
    uint32_t changedJoints = 0;
    uint64_t uploadedBytes = 0;
    uint32_t transparentDraws = 0;
    uint32_t overlayDraws = 0;
    uint32_t indirectDraws = 0;  // bins drawn this frame
    GpuStats gpu{};
    Stats last;
};

State& state()
{
    static State s;
    return s;
}

bool isAlive(uint32_t generation)
{
    return (generation & 1u) != 0;
}

Mesh* meshOf(MeshId id)
{
    State& s = state();
    if (!id || id.index >= s.meshes.size() || s.meshes[id.index].generation != id.generation)
        return nullptr;
    return &s.meshes[id.index];
}

Instance* instanceOf(InstanceId id)
{
    State& s = state();
    if (!id || id.index >= s.instances.size() || s.instances[id.index].generation != id.generation)
        return nullptr;
    return &s.instances[id.index];
}

AttributeRecord attribute(const mesh::Geometry& g, mesh::Usage usage, uint8_t index)
{
    AttributeRecord a{0, 0, static_cast<uint32_t>(gfx::VertexElement::unused), 0};
    for (const mesh::Stream& st : g.streams)
    {
        if (!st.stride)
            continue;
        for (uint8_t e = 0; e < st.elementCount; ++e)
            if (st.elements[e].usage == usage && st.elements[e].index == index)
            {
                a.offset = static_cast<uint32_t>(g.vertices.offset) + st.offset + st.elements[e].offset;
                a.stride = st.stride;
                a.type = static_cast<uint32_t>(st.elements[e].type);
                return a;
            }
    }
    return a;
}

MeshRecord meshRecord(const mesh::Geometry& g)
{
    MeshRecord r{};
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
    r.joints = attribute(g, mesh::Usage::joints, 0);
    r.jointWeights = attribute(g, mesh::Usage::jointWeights, 0);
    r.textureTransform = attribute(g, mesh::Usage::textureTransform, 0);
    return r;
}

void writeColumns(float out[3][4], const float* m)
{
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 4; ++i)
            out[j][i] = m[i * 4 + j];
}

void writeBaked(InstanceRecord& r, const Baked& b)
{
    gfx::Device* const device = bridge::device();
    r.bakedTexture = device && b.texcoordSet < kTexcoordSets ? device->descriptor(b.texture) : 0u;
    r.bakedSet = b.texcoordSet;
    r.bakedChannels = uint32_t(b.occlusionChannel) | uint32_t(b.shadowChannel) << 8 | uint32_t(b.lightChannel) << 16;
    std::memcpy(r.bakedTransform, b.uvTransform, sizeof(r.bakedTransform));
    r.bakedLight[0] = b.light[0];
    r.bakedLight[1] = b.light[1];
    r.bakedLight[2] = b.light[2];
    r.bakedLight[3] = 0.0f;
}

bool sameBaked(const Baked& a, const Baked& b)
{
    return a.texture.index == b.texture.index && a.texture.generation == b.texture.generation &&
           a.texcoordSet == b.texcoordSet && std::memcmp(a.uvTransform, b.uvTransform, sizeof(a.uvTransform)) == 0 &&
           a.occlusionChannel == b.occlusionChannel && a.shadowChannel == b.shadowChannel &&
           a.lightChannel == b.lightChannel && std::memcmp(a.light, b.light, sizeof(a.light)) == 0;
}

// Gives the instance's data runs back.
void dropData(uint32_t index)
{
    State& s = state();
    InstanceRecord& r = s.instanceRecords.rows[index];
    giveRun(s.freeData, r.firstJoint, r.jointCount * kJointRows);
    giveRun(s.freeData, r.firstTextureTransform, r.textureTransformCount * kTextureTransformRows);
    r.firstJoint = r.jointCount = 0;
    r.firstTextureTransform = r.textureTransformCount = 0;
}

void dropInstance(uint32_t index)
{
    State& s = state();
    dropData(index);
    Instance& inst = s.instances[index];
    Mesh& m = s.meshes[inst.mesh];
    const uint32_t last = m.instances.back();
    m.instances[inst.slotInMesh] = last;
    s.instances[last].slotInMesh = inst.slotInMesh;
    m.instances.pop_back();
    inst.generation += 1;  // even: free
    inst.baked = Baked();
    s.freeInstances.push_back(index);
    if (--s.liveInstances == 0)
        logf("empty: %u meshes, 0 instances", s.liveMeshes);
}

// The largest projected error, in pixels, at which a coarser level is drawn.
constexpr float kLevelPixels = 1.0f;

// How a frame's view turns an error at a distance into pixels: pixels = error * scale / distance for
// a perspective view, error * scale for an orthographic one.
struct Projection
{
    float scale = 0.0f;
    bool perspective = true;
    float nearPlane = 0.0f;
};

Projection projection(const scene::View& view)
{
    Projection p;
    uint32_t width = 0, height = 0;
    gfx::Device* const device = bridge::device();
    if (device)
        device->swapchainExtent(width, height);
    // Row vectors: the y scale is row 1, column 1; a perspective projection puts view z into w.
    p.scale = std::fabs(view.projection[5]) * 0.5f * float(height);
    p.perspective = view.projection[11] != 0.0f;
    p.nearPlane = view.nearPlane > 0.0f ? view.nearPlane : 0.01f;
    return p;
}

void worldBox(const InstanceRecord& r, const Variant& v, float world[3], float reach[3]);

// The parts an instance draws this frame: its variant's coarsest level whose error projects below
// kLevelPixels at the distance of the variant's bounding sphere, or the variant's own parts. Returns
// whether a level was picked.
bool pickParts(const Mesh& m, const Variant& v, const InstanceRecord& r, const scene::View& view, const Projection& p,
               uint32_t& firstPart, uint32_t& partCount)
{
    firstPart = v.firstPart;
    partCount = v.partCount;
    if (!v.levelCount || p.scale <= 0.0f)
        return false;
    // The world scale is the longest of the transform's axes; the distance that of the box's
    // bounding sphere (worldBox).
    float scale = 0.0f;
    for (int j = 0; j < 3; ++j)
    {
        const float axis = std::sqrt(r.transform[0][j] * r.transform[0][j] + r.transform[1][j] * r.transform[1][j] +
                                     r.transform[2][j] * r.transform[2][j]);
        scale = std::max(scale, axis);
    }
    float world[3], reach[3];
    worldBox(r, v, world, reach);
    float distance = 1.0f;
    if (p.perspective)
    {
        const float dx = world[0] - view.position[0];
        const float dy = world[1] - view.position[1];
        const float dz = world[2] - view.position[2];
        const float radius = std::sqrt(reach[0] * reach[0] + reach[1] * reach[1] + reach[2] * reach[2]);
        distance = std::max(std::sqrt(dx * dx + dy * dy + dz * dz) - radius, p.nearPlane);
    }
    const float pixelsPerError = p.scale * scale / distance;
    bool picked = false;
    for (uint32_t l = 0; l < v.levelCount; ++l)
    {
        const Level& level = m.levels[v.firstLevel + l];
        if (level.error * pixelsPerError > kLevelPixels)
            break;
        firstPart = level.firstPart;
        partCount = level.partCount;
        picked = true;
    }
    return picked;
}

// The bin of opaque draws with this pipeline and index buffer, made at first sight.
uint32_t binOf(gfx::Pipeline pipeline, gfx::Buffer indices)
{
    State& s = state();
    const auto key = std::make_pair(pipeline.index, std::make_pair(indices.index, indices.generation));
    auto found = s.binIndex.find(key);
    if (found != s.binIndex.end())
        return found->second;
    const uint32_t bin = static_cast<uint32_t>(s.bins.size());
    Bin b;
    b.pipeline = pipeline;
    b.indices = indices;
    s.bins.push_back(b);
    s.binIndex.emplace(key, bin);
    return bin;
}

// Brings the mesh's part records up to date with its materials, once a frame: each part's material
// address and its opaque bin, the pipeline its material calls for and the mesh's index buffer; a
// blended part goes to no bin and marks the mesh for the transparent bucket. When a bin changes,
// the variants' bin counts are counted again.
void binParts(Mesh& m)
{
    State& s = state();
    if (m.binnedFrame == s.frame)
        return;
    m.binnedFrame = s.frame;
    bool changed = m.variantBins.size() != m.variants.size();
    m.hasBlended = false;
    for (uint32_t p = 0; p < m.partCount; ++p)
    {
        const Part& part = m.parts[p];
        const uint32_t address = material::address(part.material);
        uint32_t bin = kNoBin;
        if (part.indexCount && address != ~0u)
        {
            const material::State ps = material::state(part.material);
            if (ps.alpha == material::AlphaMode::blended)
                m.hasBlended = true;
            else
            {
                const gfx::Pipeline pipeline =
                    material::pipeline(material::model(part.material), scene::kMaterialPass, ps);
                if (pipeline)
                    bin = binOf(pipeline, m.geometry->indices.buffer);
            }
        }
        const uint32_t row = m.firstPart + p;
        PartRecord& r = s.partRecords.rows[row];
        if ((address != ~0u && r.material != address) || r.bin != bin)
        {
            if (address != ~0u)
                r.material = address;
            r.bin = bin;
            s.partRecords.mark(row);
        }
        if (m.bins[p] != bin)
        {
            m.bins[p] = bin;
            changed = true;
        }
    }
    if (!changed)
        return;
    m.variantBins.assign(m.variants.size(), {});
    std::map<uint32_t, uint32_t> most, inForm;
    auto countForm = [&](uint32_t firstPart, uint32_t partCount) {
        inForm.clear();
        for (uint32_t p = firstPart; p < firstPart + partCount; ++p)
            if (m.bins[p] != kNoBin)
                ++inForm[m.bins[p]];
        for (const auto& n : inForm)
            most[n.first] = std::max(most[n.first], n.second);
    };
    for (size_t v = 0; v < m.variants.size(); ++v)
    {
        const Variant& variant = m.variants[v];
        most.clear();
        countForm(variant.firstPart, variant.partCount);
        for (uint32_t l = 0; l < variant.levelCount; ++l)
        {
            const Level& level = m.levels[variant.firstLevel + l];
            countForm(level.firstPart, level.partCount);
        }
        m.variantBins[v].assign(most.begin(), most.end());
    }
}

// The view's six planes in world space, as cull.slang reads them: a point p is inside where
// dot(p, xyz) + w >= 0 for all of them. From the columns of the view-projection (row vectors): clip
// x, y within w either way, and depth from 0 (reverse-Z far) to w (near).
void viewPlanes(const scene::View& view, float planes[6][4])
{
    float column[4][4];
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            column[j][i] = view.viewProjection[i * 4 + j];
    for (int i = 0; i < 4; ++i)
    {
        planes[0][i] = column[3][i] + column[0][i];
        planes[1][i] = column[3][i] - column[0][i];
        planes[2][i] = column[3][i] + column[1][i];
        planes[3][i] = column[3][i] - column[1][i];
        planes[4][i] = column[3][i] - column[2][i];
        planes[5][i] = column[2][i];
    }
}

// The box culling and the level of detail use, in the world: its centre and half extents. The
// instance's world bounds when they are set, else its variant's box placed by its transform (a box
// around the placed box).
void worldBox(const InstanceRecord& r, const Variant& v, float world[3], float reach[3])
{
    if (r.boundsMin[3] != 0.0f)
    {
        for (int i = 0; i < 3; ++i)
        {
            world[i] = 0.5f * (r.boundsMin[i] + r.boundsMax[i]);
            reach[i] = 0.5f * (r.boundsMax[i] - r.boundsMin[i]);
        }
        return;
    }
    float centre[3], extent[3];
    for (int i = 0; i < 3; ++i)
    {
        centre[i] = 0.5f * (v.boundsMin[i] + v.boundsMax[i]);
        extent[i] = 0.5f * (v.boundsMax[i] - v.boundsMin[i]);
    }
    for (int j = 0; j < 3; ++j)
    {
        world[j] = r.transform[j][0] * centre[0] + r.transform[j][1] * centre[1] + r.transform[j][2] * centre[2] +
                   r.transform[j][3];
        reach[j] = std::fabs(r.transform[j][0]) * extent[0] + std::fabs(r.transform[j][1]) * extent[1] +
                   std::fabs(r.transform[j][2]) * extent[2];
    }
}

// Whether the instance's box (worldBox) meets the view: cull.slang's test.
bool inView(const InstanceRecord& r, const Variant& v, const float planes[6][4])
{
    float world[3], reach[3];
    worldBox(r, v, world, reach);
    for (int k = 0; k < 6; ++k)
    {
        const float* p = planes[k];
        if (p[0] * world[0] + p[1] * world[1] + p[2] * world[2] + p[3] +
                std::fabs(p[0]) * reach[0] + std::fabs(p[1]) * reach[1] + std::fabs(p[2]) * reach[2] <
            0.0f)
            return false;
    }
    return true;
}

// Adds the instance's transparent parts to the bucket: every part of the level it draws at its size
// on screen when the instance fades (`all`), else only its blended parts.
void addTransparent(const Mesh& m, const Instance& inst, uint32_t index, const InstanceRecord& r,
                    const scene::View& view, const Projection& proj, bool all)
{
    State& s = state();
    const Variant& v = m.variants[inst.variant];
    const float dx = r.transform[0][3] - view.position[0];
    const float dy = r.transform[1][3] - view.position[1];
    const float dz = r.transform[2][3] - view.position[2];
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    uint32_t firstPart = 0, partCount = 0;
    pickParts(m, v, r, view, proj, firstPart, partCount);
    for (uint32_t p = firstPart; p < firstPart + partCount; ++p)
    {
        const Part& part = m.parts[p];
        if (!part.indexCount)
            continue;
        const uint32_t address = material::address(part.material);
        if (address == ~0u)
            continue;
        material::State ps = material::state(part.material);
        if (!all && ps.alpha != material::AlphaMode::blended)
            continue;
        ps.alpha = material::AlphaMode::blended;
        const gfx::Pipeline pipeline = material::pipeline(material::model(part.material), scene::kMaterialPass, ps);
        if (!pipeline)
            continue;
        s.transparent.push_back(Item{pipeline, address, inst.mesh, index, m.firstPart + p, distance});
    }
}

// Adds an overlay instance's parts to the overlay bucket: its variant's own parts, opaque ones
// first (distance -1), transparent ones (blended materials, or every part when it fades) with their
// distance.
void addOverlay(const Mesh& m, const Instance& inst, uint32_t index, const InstanceRecord& r, const scene::View& view)
{
    State& s = state();
    const Variant& v = m.variants[inst.variant];
    const float dx = r.transform[0][3] - view.position[0];
    const float dy = r.transform[1][3] - view.position[1];
    const float dz = r.transform[2][3] - view.position[2];
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    const bool fading = inst.opacity < 1.0f;
    for (uint32_t p = v.firstPart; p < v.firstPart + v.partCount; ++p)
    {
        const Part& part = m.parts[p];
        if (!part.indexCount)
            continue;
        const uint32_t address = material::address(part.material);
        if (address == ~0u)
            continue;
        material::State ps = material::state(part.material);
        const bool blended = fading || ps.alpha == material::AlphaMode::blended;
        if (blended)
            ps.alpha = material::AlphaMode::blended;
        const gfx::Pipeline pipeline = material::pipeline(material::model(part.material), scene::kMaterialPass, ps);
        if (!pipeline)
            continue;
        s.overlay.push_back(Item{pipeline, address, inst.mesh, index, m.firstPart + p, blended ? distance : -1.0f,
                                 inst.layer == Layer::overlayView});
    }
}

// An instance moved last frame and not this one: its previous transform catches up.
void settlePrevious()
{
    State& s = state();
    for (uint32_t index : s.movedLast)
    {
        Instance& inst = s.instances[index];
        if (!isAlive(inst.generation) || inst.movedFrame == s.frame)
            continue;
        InstanceRecord& r = s.instanceRecords.rows[index];
        if (std::memcmp(r.previous, r.transform, sizeof(r.previous)) != 0)
        {
            std::memcpy(r.previous, r.transform, sizeof(r.previous));
            s.instanceRecords.mark(index);
        }
        for (uint32_t j = 0; j < r.jointCount; ++j)
        {
            DataRow* const rows = &s.dataRows.rows[r.firstJoint + j * kJointRows];
            if (std::memcmp(rows + 3, rows, 3 * sizeof(DataRow)) != 0)
            {
                std::memcpy(rows + 3, rows, 3 * sizeof(DataRow));
                for (uint32_t k = 3; k < kJointRows; ++k)
                    s.dataRows.mark(r.firstJoint + j * kJointRows + k);
            }
        }
    }
}

// Called before the instance's transform or a joint changes. At its first change in a frame, what
// was drawn last becomes the previous transform and the previous joints, and the instance joins
// the moved list, whose previous values catch up the frame after it stops moving.
void beginMove(Instance& inst, uint32_t index)
{
    State& s = state();
    if (inst.movedFrame == s.frame)
        return;
    inst.movedFrame = s.frame;
    s.moved.push_back(index);
    InstanceRecord& r = s.instanceRecords.rows[index];
    std::memcpy(r.previous, r.transform, sizeof(r.previous));
    s.instanceRecords.mark(index);
    for (uint32_t j = 0; j < r.jointCount; ++j)
    {
        const uint32_t row = r.firstJoint + j * kJointRows;
        std::memcpy(&s.dataRows.rows[row + 3], &s.dataRows.rows[row], 3 * sizeof(DataRow));
        for (uint32_t k = 3; k < kJointRows; ++k)
            s.dataRows.mark(row + k);
    }
}

} // namespace

MeshId addMesh(const MeshDesc& desc)
{
    State& s = state();
    const char* const name = desc.name ? desc.name : "?";
    if (!desc.geometry || !desc.geometry->vertices || !desc.geometry->indices || !desc.parts || !desc.partCount ||
        !desc.variants || !desc.variantCount)
    {
        logf("mesh %s not added: no geometry, parts or variants", name);
        return MeshId();
    }
    if (desc.levelCount && !desc.levels)
    {
        logf("mesh %s not added: %u levels without their records", name, desc.levelCount);
        return MeshId();
    }
    for (uint32_t v = 0; v < desc.variantCount; ++v)
    {
        const Variant& variant = desc.variants[v];
        if (variant.firstPart + variant.partCount > desc.partCount ||
            variant.firstLevel + variant.levelCount > desc.levelCount)
        {
            logf("mesh %s not added: variant %u reaches past its %u parts or %u levels", name, v, desc.partCount,
                 desc.levelCount);
            return MeshId();
        }
    }
    for (uint32_t l = 0; l < desc.levelCount; ++l)
        if (desc.levels[l].firstPart + desc.levels[l].partCount > desc.partCount)
        {
            logf("mesh %s not added: level %u reaches past its %u parts", name, l, desc.partCount);
            return MeshId();
        }

    uint32_t index;
    if (!s.freeMeshes.empty())
    {
        index = s.freeMeshes.back();
        s.freeMeshes.pop_back();
    }
    else
    {
        index = static_cast<uint32_t>(s.meshes.size());
        s.meshes.emplace_back();
        s.meshRecords.resize(index + 1);
    }
    Mesh& m = s.meshes[index];
    m.generation += 1;  // odd: alive
    m.geometry = desc.geometry;
    m.parts.assign(desc.parts, desc.parts + desc.partCount);
    m.variants.assign(desc.variants, desc.variants + desc.variantCount);
    if (desc.levelCount)
        m.levels.assign(desc.levels, desc.levels + desc.levelCount);
    else
        m.levels.clear();
    m.instances.clear();
    m.name = name;
    m.partCount = desc.partCount;
    m.bins.assign(desc.partCount, kStaleBin);
    m.variantBins.clear();
    m.hasBlended = false;
    m.binnedFrame = 0;

    m.firstPart = takeRun(s.partRecords, s.freeParts, desc.partCount);
    m.firstVariant = takeRun(s.variantRecords, s.freeVariants, desc.variantCount);
    m.firstLevel = takeRun(s.levelRecords, s.freeLevels, desc.levelCount);
    for (uint32_t v = 0; v < desc.variantCount; ++v)
    {
        const Variant& variant = desc.variants[v];
        VariantRecord& r = s.variantRecords.rows[m.firstVariant + v];
        r = VariantRecord{};
        r.firstPart = m.firstPart + variant.firstPart;
        r.partCount = variant.partCount;
        r.firstLevel = m.firstLevel + variant.firstLevel;
        r.levelCount = variant.levelCount;
        for (int i = 0; i < 3; ++i)
        {
            r.boundsMin[i] = variant.boundsMin[i];
            r.boundsMax[i] = variant.boundsMax[i];
        }
        s.variantRecords.mark(m.firstVariant + v);
    }
    for (uint32_t l = 0; l < desc.levelCount; ++l)
    {
        LevelRecord& r = s.levelRecords.rows[m.firstLevel + l];
        r = LevelRecord{};
        r.firstPart = m.firstPart + desc.levels[l].firstPart;
        r.partCount = desc.levels[l].partCount;
        r.error = desc.levels[l].error;
        s.levelRecords.mark(m.firstLevel + l);
    }
    for (uint32_t p = 0; p < desc.partCount; ++p)
    {
        const Part& part = desc.parts[p];
        PartRecord& r = s.partRecords.rows[m.firstPart + p];
        r = PartRecord{};
        r.mesh = index;
        const uint32_t address = material::address(part.material);
        r.material = address == ~0u ? 0u : address;
        r.firstIndex = part.firstIndex;
        r.indexCount = part.indexCount;
        r.vertexOffset = part.vertexOffset;
        r.bin = kNoBin;
        s.partRecords.mark(m.firstPart + p);
    }
    s.meshRecords.rows[index] = meshRecord(*desc.geometry);
    s.meshRecords.rows[index].firstVariant = m.firstVariant;
    s.meshRecords.rows[index].indexBase = static_cast<uint32_t>(desc.geometry->indices.offset / sizeof(uint16_t));
    s.meshRecords.mark(index);
    ++s.liveMeshes;
    return MeshId{index, m.generation};
}

void removeMesh(MeshId id)
{
    State& s = state();
    Mesh* const m = meshOf(id);
    if (!m)
        return;
    while (!m->instances.empty())
        dropInstance(m->instances.back());
    giveRun(s.freeParts, m->firstPart, m->partCount);
    giveRun(s.freeVariants, m->firstVariant, static_cast<uint32_t>(m->variants.size()));
    giveRun(s.freeLevels, m->firstLevel, static_cast<uint32_t>(m->levels.size()));
    m->generation += 1;
    m->geometry = nullptr;
    std::vector<Part>().swap(m->parts);
    std::vector<Variant>().swap(m->variants);
    std::vector<Level>().swap(m->levels);
    std::vector<uint32_t>().swap(m->instances);
    std::vector<uint32_t>().swap(m->bins);
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>>().swap(m->variantBins);
    m->name.clear();
    s.freeMeshes.push_back(id.index);
    --s.liveMeshes;
}

void setMaterial(MeshId id, uint32_t part, material::Instance instance)
{
    State& s = state();
    Mesh* const m = meshOf(id);
    if (!m || part >= m->partCount)
        return;
    m->parts[part].material = instance;
    m->binnedFrame = 0;  // binned again at its next touch
    const uint32_t address = material::address(instance);
    PartRecord& r = s.partRecords.rows[m->firstPart + part];
    const uint32_t value = address == ~0u ? 0u : address;
    if (r.material != value)
    {
        r.material = value;
        s.partRecords.mark(m->firstPart + part);
    }
}

InstanceId addInstance(const InstanceDesc& desc)
{
    State& s = state();
    Mesh* const m = meshOf(desc.mesh);
    if (!m || desc.variant >= m->variants.size() || !desc.transform)
        return InstanceId();
    uint32_t index;
    if (!s.freeInstances.empty())
    {
        index = s.freeInstances.back();
        s.freeInstances.pop_back();
    }
    else
    {
        index = static_cast<uint32_t>(s.instances.size());
        s.instances.emplace_back();
        s.instanceRecords.resize(index + 1);
    }
    Instance& inst = s.instances[index];
    inst.generation += 1;
    inst.mesh = desc.mesh.index;
    inst.slotInMesh = static_cast<uint32_t>(m->instances.size());
    m->instances.push_back(index);
    inst.variant = desc.variant;
    inst.opacity = desc.opacity;
    inst.baked = desc.baked;
    inst.layer = desc.layer;
    // touchedFrame is kept: a slot freed and reused in one frame is already in the live list once.
    inst.movedFrame = 0;

    InstanceRecord& r = s.instanceRecords.rows[index];
    r = InstanceRecord{};
    writeColumns(r.transform, desc.transform);
    std::memcpy(r.previous, r.transform, sizeof(r.previous));
    r.mesh = desc.mesh.index;
    r.variant = desc.variant;
    r.opacity = desc.opacity;
    r.sunVisibility = desc.visibility.sun;
    r.skyVisibility = desc.visibility.sky;
    writeBaked(r, desc.baked);
    s.instanceRecords.mark(index);
    ++s.liveInstances;
    return InstanceId{index, inst.generation};
}

void removeInstance(InstanceId id)
{
    if (instanceOf(id))
        dropInstance(id.index);
}

bool alive(InstanceId id)
{
    return instanceOf(id) != nullptr;
}

bool alive(MeshId id)
{
    return meshOf(id) != nullptr;
}

void setTransform(InstanceId id, const float* transform)
{
    State& s = state();
    Instance* const inst = instanceOf(id);
    if (!inst || !transform)
        return;
    float columns[3][4];
    writeColumns(columns, transform);
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    if (std::memcmp(columns, r.transform, sizeof(columns)) == 0)
        return;
    beginMove(*inst, id.index);
    std::memcpy(r.transform, columns, sizeof(columns));
    s.instanceRecords.mark(id.index);
    ++s.changedTransforms;
}

void setVariant(InstanceId id, uint32_t variant)
{
    State& s = state();
    Instance* const inst = instanceOf(id);
    if (!inst || inst->variant == variant || variant >= s.meshes[inst->mesh].variants.size())
        return;
    inst->variant = variant;
    s.instanceRecords.rows[id.index].variant = variant;
    s.instanceRecords.mark(id.index);
}

void setOpacity(InstanceId id, float opacity)
{
    State& s = state();
    Instance* const inst = instanceOf(id);
    if (!inst || inst->opacity == opacity)
        return;
    inst->opacity = opacity;
    s.instanceRecords.rows[id.index].opacity = opacity;
    s.instanceRecords.mark(id.index);
}

void setBaked(InstanceId id, const Baked& baked)
{
    State& s = state();
    Instance* const inst = instanceOf(id);
    if (!inst || sameBaked(inst->baked, baked))
        return;
    inst->baked = baked;
    writeBaked(s.instanceRecords.rows[id.index], baked);
    s.instanceRecords.mark(id.index);
}

void setWorldBounds(InstanceId id, const float* boundsMin, const float* boundsMax)
{
    State& s = state();
    if (!instanceOf(id))
        return;
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    float lo[4] = {0.0f, 0.0f, 0.0f, 0.0f}, hi[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (boundsMin && boundsMax)
    {
        for (int i = 0; i < 3; ++i)
        {
            lo[i] = boundsMin[i];
            hi[i] = boundsMax[i];
        }
        lo[3] = 1.0f;
    }
    if (std::memcmp(lo, r.boundsMin, sizeof(lo)) == 0 && std::memcmp(hi, r.boundsMax, sizeof(hi)) == 0)
        return;
    std::memcpy(r.boundsMin, lo, sizeof(lo));
    std::memcpy(r.boundsMax, hi, sizeof(hi));
    s.instanceRecords.mark(id.index);
}

void setLayer(InstanceId id, Layer layer)
{
    Instance* const inst = instanceOf(id);
    if (inst)
        inst->layer = layer;
}

void setVisibility(InstanceId id, const Visibility& visibility)
{
    State& s = state();
    if (!instanceOf(id))
        return;
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    if (r.sunVisibility == visibility.sun && r.skyVisibility == visibility.sky)
        return;
    r.sunVisibility = visibility.sun;
    r.skyVisibility = visibility.sky;
    s.instanceRecords.mark(id.index);
}

void setJoints(InstanceId id, const float* const* joints, uint32_t count)
{
    State& s = state();
    Instance* const inst = instanceOf(id);
    if (!inst || (count && !joints))
        return;
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    if (r.jointCount != count)
    {
        // A new run, with every joint's previous transform its transform.
        giveRun(s.freeData, r.firstJoint, r.jointCount * kJointRows);
        r.firstJoint = takeRun(s.dataRows, s.freeData, count * kJointRows);
        r.jointCount = count;
        s.instanceRecords.mark(id.index);
        for (uint32_t j = 0; j < count; ++j)
        {
            const uint32_t row = r.firstJoint + j * kJointRows;
            float columns[3][4];
            writeColumns(columns, joints[j]);
            std::memcpy(&s.dataRows.rows[row], columns, sizeof(columns));
            std::memcpy(&s.dataRows.rows[row + 3], columns, sizeof(columns));
            for (uint32_t k = 0; k < kJointRows; ++k)
                s.dataRows.mark(row + k);
        }
        s.changedJoints += count;
        return;
    }
    for (uint32_t j = 0; j < count; ++j)
    {
        const uint32_t row = r.firstJoint + j * kJointRows;
        float columns[3][4];
        writeColumns(columns, joints[j]);
        if (std::memcmp(&s.dataRows.rows[row], columns, sizeof(columns)) == 0)
            continue;
        beginMove(*inst, id.index);
        std::memcpy(&s.dataRows.rows[row], columns, sizeof(columns));
        for (uint32_t k = 0; k < 3; ++k)
            s.dataRows.mark(row + k);
        ++s.changedJoints;
    }
}

void setTextureTransforms(InstanceId id, const float* transforms, uint32_t count)
{
    State& s = state();
    if (!instanceOf(id) || (count && !transforms))
        return;
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    if (r.textureTransformCount != count)
    {
        giveRun(s.freeData, r.firstTextureTransform, r.textureTransformCount * kTextureTransformRows);
        r.firstTextureTransform = takeRun(s.dataRows, s.freeData, count * kTextureTransformRows);
        r.textureTransformCount = count;
        s.instanceRecords.mark(id.index);
        for (uint32_t k = 0; k < count * kTextureTransformRows; ++k)
            s.dataRows.rows[r.firstTextureTransform + k] = DataRow{{0.0f, 0.0f, 0.0f, 0.0f}};
    }
    for (uint32_t t = 0; t < count; ++t)
    {
        const float* const m = transforms + t * 6;
        const DataRow rows[2] = {{{m[0], m[1], m[2], 0.0f}}, {{m[3], m[4], m[5], 0.0f}}};
        const uint32_t row = r.firstTextureTransform + t * kTextureTransformRows;
        if (std::memcmp(&s.dataRows.rows[row], rows, sizeof(rows)) == 0)
            continue;
        std::memcpy(&s.dataRows.rows[row], rows, sizeof(rows));
        s.dataRows.mark(row);
        s.dataRows.mark(row + 1);
    }
}

void touch(InstanceId id)
{
    State& s = state();
    Instance* const inst = instanceOf(id);
    if (!inst || inst->touchedFrame == s.frame)
        return;
    inst->touchedFrame = s.frame;
    s.touched.push_back(id.index);
}

void beginFrame()
{
    State& s = state();
    ++s.frame;
    s.built = false;
    s.touched.clear();
    s.movedLast.swap(s.moved);
    s.moved.clear();
    s.gpuLive.clear();
    s.transparent.clear();
    s.overlay.clear();
    s.frameBins.clear();
    s.changedTransforms = 0;
    s.changedJoints = 0;
    s.uploadedBytes = 0;
    s.transparentDraws = 0;
    s.overlayDraws = 0;
    s.indirectDraws = 0;
}

void cull(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || s.built)
        return;
    s.built = true;
    settlePrevious();

    // The live list: the culling pass takes the opaque instances; fading instances and blended parts
    // are tested here and go to the transparent bucket.
    const scene::View& view = scene::view();
    const Projection proj = projection(view);
    CullConstants constants{};
    viewPlanes(view, constants.planes);
    for (Bin& b : s.bins)
        b.capacity = 0;
    for (uint32_t index : s.touched)
    {
        const Instance& inst = s.instances[index];
        if (!isAlive(inst.generation))
            continue;
        Mesh& m = s.meshes[inst.mesh];
        binParts(m);
        const InstanceRecord& r = s.instanceRecords.rows[index];
        if (inst.layer != Layer::world)
        {
            addOverlay(m, inst, index, r, view);
            continue;
        }
        const bool fading = inst.opacity < 1.0f;
        if ((fading || m.hasBlended) && inView(r, m.variants[inst.variant], constants.planes))
            addTransparent(m, inst, index, r, view, proj, fading);
        if (fading)
            continue;
        s.gpuLive.push_back(index);
        for (const auto& n : m.variantBins[inst.variant])
            s.bins[n.first].capacity += n.second;
    }
    std::stable_sort(s.transparent.begin(), s.transparent.end(),
                     [](const Item& a, const Item& b) { return a.distance > b.distance; });
    // Opaque overlay parts (distance -1) first, by pipeline; then the transparent ones back to front.
    std::stable_sort(s.overlay.begin(), s.overlay.end(), [](const Item& a, const Item& b) {
        const bool ao = a.distance < 0.0f, bo = b.distance < 0.0f;
        if (ao != bo)
            return ao;
        if (ao)
            return a.ownView != b.ownView ? b.ownView : a.pipeline.index < b.pipeline.index;
        return a.distance > b.distance;
    });

    s.uploadedBytes += s.meshRecords.flush(*device);
    s.uploadedBytes += s.partRecords.flush(*device);
    s.uploadedBytes += s.instanceRecords.flush(*device);
    s.uploadedBytes += s.variantRecords.flush(*device);
    s.uploadedBytes += s.levelRecords.flush(*device);
    s.uploadedBytes += s.dataRows.flush(*device);

    // The statistics of the frame that last used this readback buffer, which the GPU has finished.
    const uint32_t ring = static_cast<uint32_t>(s.frame % kStatsRing);
    if (s.statsFrame[ring])
    {
        if (const void* mapped = device->mapped(s.statsReadback[ring]))
            std::memcpy(&s.gpu, mapped, sizeof(s.gpu));
        s.statsFrame[ring] = 0;
    }

    if (!s.cullPipeline)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "cull";
        cd.name = "gpuscene cull";
        s.cullPipeline = device->createComputePipeline(cd);
    }
    if (s.gpuLive.empty() || !s.cullPipeline || !s.meshRecords.buffer || !s.partRecords.buffer ||
        !s.instanceRecords.buffer || !s.variantRecords.buffer)
    {
        s.gpu = GpuStats{};
        return;
    }

    // Each bin's run of draws: its first draw and its capacity, in bin order.
    uint32_t total = 0;
    for (uint32_t b = 0; b < s.bins.size(); ++b)
    {
        Bin& bin = s.bins[b];
        bin.first = total;
        total += bin.capacity;
        if (bin.capacity)
            s.frameBins.push_back(b);
    }
    std::sort(s.frameBins.begin(), s.frameBins.end(), [&s](uint32_t a, uint32_t b) {
        return s.bins[a].pipeline.index != s.bins[b].pipeline.index ? s.bins[a].pipeline.index < s.bins[b].pipeline.index
                                                                      : a < b;
    });
    const uint32_t binCount = static_cast<uint32_t>(s.bins.size());
    const uint64_t statsOffset = (uint64_t(binCount) * 4 + 15) & ~uint64_t(15);
    if (!total || !s.commands.reserve(*device, uint64_t(total) * sizeof(gfx::DrawIndexedArgs)) ||
        !s.drawRecords.reserve(*device, uint64_t(total) * sizeof(DrawRecord)) ||
        !s.counts.reserve(*device, statsOffset + sizeof(GpuStats)))
    {
        s.frameBins.clear();
        return;
    }
    if (!s.statsReadback[ring])
    {
        gfx::BufferDesc bd;
        bd.size = sizeof(GpuStats);
        bd.memory = gfx::Memory::readback;
        bd.name = "gpuscene statistics";
        s.statsReadback[ring] = device->createBuffer(bd);
    }

    const gfx::TransientAllocation live = device->transient(s.gpuLive.size() * sizeof(uint32_t), 16);
    const gfx::TransientAllocation binTable = device->transient(uint64_t(binCount) * 8, 16);
    const gfx::TransientAllocation constantBlock = device->transient(sizeof(CullConstants), 16);
    if (!live || !binTable || !constantBlock)
    {
        s.frameBins.clear();
        return;  // logged by the graphics layer
    }
    std::memcpy(live.data, s.gpuLive.data(), s.gpuLive.size() * sizeof(uint32_t));
    uint32_t* const ranges = static_cast<uint32_t*>(binTable.data);
    for (uint32_t b = 0; b < binCount; ++b)
    {
        ranges[b * 2] = s.bins[b].first;
        ranges[b * 2 + 1] = s.bins[b].capacity;
    }
    constants.camera[0] = view.position[0];
    constants.camera[1] = view.position[1];
    constants.camera[2] = view.position[2];
    constants.camera[3] = proj.nearPlane;
    constants.lod[0] = proj.scale;
    constants.lod[1] = proj.perspective ? 1.0f : 0.0f;
    constants.lod[2] = kLevelPixels;
    std::memcpy(constantBlock.data, &constants, sizeof(constants));

    CullPush push{};
    push.constantsBuffer = device->descriptor(constantBlock.buffer);
    push.constantsOffset = static_cast<uint32_t>(constantBlock.offset);
    push.liveBuffer = device->descriptor(live.buffer);
    push.liveOffset = static_cast<uint32_t>(live.offset);
    push.liveCount = static_cast<uint32_t>(s.gpuLive.size());
    push.binBuffer = device->descriptor(binTable.buffer);
    push.binOffset = static_cast<uint32_t>(binTable.offset);
    push.meshBuffer = device->descriptor(s.meshRecords.buffer);
    push.partBuffer = device->descriptor(s.partRecords.buffer);
    push.instanceBuffer = device->descriptor(s.instanceRecords.buffer);
    push.variantBuffer = device->descriptor(s.variantRecords.buffer);
    push.levelBuffer = s.levelRecords.buffer ? device->descriptor(s.levelRecords.buffer) : 0u;
    push.commandBuffer = device->descriptor(s.commands.buffer);
    push.drawBuffer = device->descriptor(s.drawRecords.buffer);
    push.countBuffer = device->descriptor(s.counts.buffer);
    push.statsOffset = static_cast<uint32_t>(statsOffset);

    cmd.fill(s.counts.buffer, 0, statsOffset + sizeof(GpuStats), 0);
    cmd.dispatch(s.cullPipeline, &push, sizeof(push), (push.liveCount + 63) / 64, 1, 1, "cull");
    s.indirectDraws = static_cast<uint32_t>(s.frameBins.size());
    if (s.statsReadback[ring] && cmd.copy(s.counts.buffer, statsOffset, s.statsReadback[ring], 0, sizeof(GpuStats)))
        s.statsFrame[ring] = s.frame;
}

namespace {

// Draws a CPU-built bucket one item at a time, with the frame constants `frame`, or `ownFrame` for an
// overlayView instance's item. Returns the draws.
uint32_t drawItems(gfx::CommandList& cmd, std::vector<Item>& items, const scene::FrameRef& frame,
                   const scene::FrameRef& ownFrame)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (items.empty())
        return 0;
    const gfx::TransientAllocation table = device->transient(items.size() * sizeof(DrawRecord), 16);
    if (!table)
    {
        items.clear();
        return 0;  // logged by the graphics layer
    }
    DrawRecord* const records = static_cast<DrawRecord*>(table.data);
    for (size_t i = 0; i < items.size(); ++i)
        records[i] = DrawRecord{items[i].instance, items[i].part};
    Push push{frame.buffer,
              frame.offset,
              device->descriptor(s.meshRecords.buffer),
              device->descriptor(s.partRecords.buffer),
              device->descriptor(s.instanceRecords.buffer),
              device->descriptor(table.buffer),
              static_cast<uint32_t>(table.offset),
              material::buffer(),
              device->descriptor(s.dataRows.buffer),
              {0u, 0u, 0u}};
    uint32_t pipeline = 0;
    bool own = false;
    uint32_t boundMesh = ~0u;
    for (uint32_t i = 0; i < items.size(); ++i)
    {
        const Item& item = items[i];
        if (item.pipeline.index != pipeline || item.ownView != own)
        {
            pipeline = item.pipeline.index;
            own = item.ownView;
            push.frameBuffer = own ? ownFrame.buffer : frame.buffer;
            push.frameOffset = own ? ownFrame.offset : frame.offset;
            cmd.setPipeline(item.pipeline);
            cmd.pushConstants(&push, sizeof(push));
        }
        const Mesh& m = s.meshes[item.mesh];
        if (item.mesh != boundMesh)
        {
            boundMesh = item.mesh;
            cmd.setIndexBuffer(m.geometry->indices.buffer, m.geometry->indices.offset, gfx::IndexType::uint16);
        }
        const PartRecord& p = s.partRecords.rows[item.part];
        cmd.drawIndexed(p.indexCount, 1, p.firstIndex, p.vertexOffset, i);
    }
    const uint32_t drawn = static_cast<uint32_t>(items.size());
    items.clear();
    return drawn;
}

} // namespace

void draw(gfx::CommandList& cmd, Bucket bucket, const scene::FrameRef* overlayFrame)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || !s.built || !s.meshRecords.buffer || !s.partRecords.buffer || !s.instanceRecords.buffer ||
        !s.dataRows.buffer)
        return;
    const scene::FrameRef frame = scene::frame();

    if (bucket == Bucket::opaque)
    {
        if (s.frameBins.empty())
            return;
        const Push push{frame.buffer,
                        frame.offset,
                        device->descriptor(s.meshRecords.buffer),
                        device->descriptor(s.partRecords.buffer),
                        device->descriptor(s.instanceRecords.buffer),
                        device->descriptor(s.drawRecords.buffer),
                        0u,
                        material::buffer(),
                        device->descriptor(s.dataRows.buffer),
                        {0u, 0u, 0u}};
        uint32_t pipeline = 0;
        for (uint32_t b : s.frameBins)
        {
            const Bin& bin = s.bins[b];
            if (bin.pipeline.index != pipeline)
            {
                pipeline = bin.pipeline.index;
                cmd.setPipeline(bin.pipeline);
                cmd.pushConstants(&push, sizeof(push));
            }
            cmd.setIndexBuffer(bin.indices, 0, gfx::IndexType::uint16);
            cmd.drawIndexedIndirect(s.commands.buffer, uint64_t(bin.first) * sizeof(gfx::DrawIndexedArgs),
                                    s.counts.buffer, uint64_t(b) * 4, bin.capacity);
        }
        s.frameBins.clear();
        return;
    }
    if (bucket == Bucket::overlay)
    {
        s.overlayDraws += drawItems(cmd, s.overlay, frame, overlayFrame ? *overlayFrame : frame);
        return;
    }
    s.transparentDraws += drawItems(cmd, s.transparent, frame, frame);
}

void endFrame()
{
    State& s = state();
    s.last.meshes = s.liveMeshes;
    s.last.instances = s.liveInstances;
    s.last.live = static_cast<uint32_t>(s.touched.size());
    s.last.changedTransforms = s.changedTransforms;
    s.last.visible = s.gpu.visible;
    s.last.draws = s.gpu.draws;
    s.last.levelDraws = s.gpu.levelDraws;
    s.last.triangles = s.gpu.triangles;
    s.last.droppedDraws = s.gpu.dropped;
    s.last.transparentDraws = s.transparentDraws;
    s.last.overlayDraws = s.overlayDraws;
    s.last.joints = s.changedJoints;
    s.last.bins = s.indirectDraws;
    s.last.uploadedBytes = s.uploadedBytes;
    s.transparent.clear();
    s.overlay.clear();
    s.frameBins.clear();
    gfx::Device* const device = bridge::device();
    if (device)
    {
        device->addCount("gpuscene instances", s.last.instances);
        device->addCount("gpuscene live", s.last.live);
        device->addCount("gpuscene changed transforms", s.last.changedTransforms);
        device->addCount("gpuscene visible", s.last.visible);
        device->addCount("gpuscene draws", s.last.draws);
        device->addCount("gpuscene level draws", s.last.levelDraws);
        device->addCount("gpuscene triangles", s.last.triangles);
        device->addCount("gpuscene dropped draws", s.last.droppedDraws);
        device->addCount("gpuscene transparent draws", s.last.transparentDraws);
        device->addCount("gpuscene overlay draws", s.last.overlayDraws);
        device->addCount("gpuscene changed joints", s.last.joints);
        device->addCount("gpuscene indirect draws", s.last.bins);
        device->addCount("gpuscene uploaded bytes", s.last.uploadedBytes);
    }
}

void logCounts(const char* when)
{
    const State& s = state();
    logf("%s: %u meshes, %u instances", when, s.liveMeshes, s.liveInstances);
}

void prepare()
{
    gfx::Device* const device = bridge::device();
    if (device)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "cull";
        cd.name = "gpuscene cull";
        state().cullPipeline = device->createComputePipeline(cd);
    }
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

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    s.meshRecords.release(device);
    s.partRecords.release(device);
    s.instanceRecords.release(device);
    s.variantRecords.release(device);
    s.levelRecords.release(device);
    s.dataRows.release(device);
    s.commands.release(device);
    s.drawRecords.release(device);
    s.counts.release(device);
    for (uint32_t i = 0; i < kStatsRing; ++i)
    {
        if (device)
            device->destroy(s.statsReadback[i]);
        s.statsReadback[i] = gfx::Buffer();
        s.statsFrame[i] = 0;
    }
    // Pipelines and bins go with the device; every mesh is binned again at its next touch.
    s.cullPipeline = gfx::Pipeline();
    s.bins.clear();
    s.binIndex.clear();
    s.frameBins.clear();
    for (Mesh& m : s.meshes)
    {
        std::fill(m.bins.begin(), m.bins.end(), kStaleBin);
        m.binnedFrame = 0;
    }
}

Stats stats()
{
    return state().last;
}

} // namespace gpuscene
} // namespace rendvk
