// rend-rewrite M3.6: the GPU scene; see GpuScene.h.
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

// A mesh's geometry.
struct MeshRecord
{
    uint32_t buffer;    // the vertex range's block, as a bindless buffer index
    uint32_t pad[3];
    float scale[4];     // position x, y, z, texture coordinates
    AttributeRecord position;
    AttributeRecord normal;
    AttributeRecord tangent;
    AttributeRecord texcoord[kTexcoordSets];
};
static_assert(sizeof(MeshRecord) == 208, "MeshRecord matches meshscene.slang");

struct PartRecord
{
    uint32_t mesh;
    uint32_t material;  // the instance's row address in the material buffer
    uint32_t firstIndex;
    uint32_t indexCount;
    int32_t vertexOffset;
    uint32_t pad[3];
};
static_assert(sizeof(PartRecord) == 32, "PartRecord matches meshscene.slang");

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
    uint32_t pad[2];
    float bakedTransform[4];  // uv * xy + zw
    float bakedLight[4];      // rgb: lux per unit of the light channel
};
static_assert(sizeof(InstanceRecord) == 160, "InstanceRecord matches meshscene.slang");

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
};
static_assert(sizeof(Push) == 32, "Push matches meshscene.slang");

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

struct Mesh
{
    uint32_t generation = 0;  // odd while alive
    const mesh::Geometry* geometry = nullptr;
    uint32_t firstPart = 0;
    uint32_t partCount = 0;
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
    uint64_t touchedFrame = 0;
    uint64_t movedFrame = 0;  // the frame its transform was last set to a new value
};

// One draw of a frame: an instance's part with its pipeline.
struct Item
{
    gfx::Pipeline pipeline;
    uint32_t material;
    uint32_t mesh;
    uint32_t instance;
    uint32_t part;
    float distance;
};

struct State
{
    Table<MeshRecord> meshRecords{"gpuscene meshes"};
    Table<PartRecord> partRecords{"gpuscene parts"};
    Table<InstanceRecord> instanceRecords{"gpuscene instances"};
    std::vector<Mesh> meshes;
    std::vector<uint32_t> freeMeshes;
    std::map<uint32_t, std::vector<uint32_t>> freeParts;  // part count -> first parts
    std::vector<Instance> instances;
    std::vector<uint32_t> freeInstances;
    uint32_t liveMeshes = 0;
    uint32_t liveInstances = 0;

    uint64_t frame = 1;
    bool built = false;  // the frame's buckets are built
    std::vector<uint32_t> touched;
    std::vector<uint32_t> moved;      // instances whose transform changed this frame
    std::vector<uint32_t> movedLast;  // and last frame
    std::vector<Item> items[2];       // by Bucket

    uint32_t changedTransforms = 0;
    uint64_t uploadedBytes = 0;
    uint32_t draws = 0;
    uint32_t levelDraws = 0;
    uint64_t triangles = 0;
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

void dropInstance(uint32_t index)
{
    State& s = state();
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
    float centre[3], extent[3];
    for (int i = 0; i < 3; ++i)
    {
        centre[i] = 0.5f * (v.boundsMin[i] + v.boundsMax[i]);
        extent[i] = 0.5f * (v.boundsMax[i] - v.boundsMin[i]);
    }
    // The world scale is the longest of the transform's axes.
    float scale = 0.0f;
    float world[3];
    for (int j = 0; j < 3; ++j)
    {
        world[j] = r.transform[j][0] * centre[0] + r.transform[j][1] * centre[1] + r.transform[j][2] * centre[2] +
                   r.transform[j][3];
        const float axis = std::sqrt(r.transform[0][j] * r.transform[0][j] + r.transform[1][j] * r.transform[1][j] +
                                     r.transform[2][j] * r.transform[2][j]);
        scale = std::max(scale, axis);
    }
    float distance = 1.0f;
    if (p.perspective)
    {
        const float dx = world[0] - view.position[0];
        const float dy = world[1] - view.position[1];
        const float dz = world[2] - view.position[2];
        const float radius = scale * std::sqrt(extent[0] * extent[0] + extent[1] * extent[1] + extent[2] * extent[2]);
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

// Plans the frame's draws from the live list: every part of each touched instance's variant, or of
// the level of it picked for the instance's size on screen, with the pipeline its material and the
// instance's opacity call for.
void build()
{
    State& s = state();
    s.items[0].clear();
    s.items[1].clear();
    const scene::View& view = scene::view();
    const Projection proj = projection(view);
    for (uint32_t index : s.touched)
    {
        const Instance& inst = s.instances[index];
        if (!isAlive(inst.generation))
            continue;
        Mesh& m = s.meshes[inst.mesh];
        const Variant& v = m.variants[inst.variant];
        const InstanceRecord& r = s.instanceRecords.rows[index];
        const float dx = r.transform[0][3] - view.position[0];
        const float dy = r.transform[1][3] - view.position[1];
        const float dz = r.transform[2][3] - view.position[2];
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        uint32_t firstPart = 0, partCount = 0;
        const bool level = pickParts(m, v, r, view, proj, firstPart, partCount);
        for (uint32_t p = firstPart; p < firstPart + partCount; ++p)
        {
            const Part& part = m.parts[p];
            if (!part.indexCount)
                continue;
            const uint32_t address = material::address(part.material);
            if (address == ~0u)
                continue;
            const uint32_t row = m.firstPart + p;
            if (s.partRecords.rows[row].material != address)
            {
                s.partRecords.rows[row].material = address;
                s.partRecords.mark(row);
            }
            material::State ps = material::state(part.material);
            const bool transparent = inst.opacity < 1.0f || ps.alpha == material::AlphaMode::blended;
            if (transparent)
                ps.alpha = material::AlphaMode::blended;
            const gfx::Pipeline pipeline = material::pipeline(material::model(part.material), scene::kMaterialPass, ps);
            if (!pipeline)
                continue;
            s.items[transparent ? 1 : 0].push_back(Item{pipeline, address, inst.mesh, index, row, distance});
            s.triangles += part.indexCount / 3;
            if (level)
                ++s.levelDraws;
        }
    }
    std::sort(s.items[0].begin(), s.items[0].end(), [](const Item& a, const Item& b) {
        if (a.pipeline.index != b.pipeline.index)
            return a.pipeline.index < b.pipeline.index;
        if (a.material != b.material)
            return a.material < b.material;
        if (a.mesh != b.mesh)
            return a.mesh < b.mesh;
        return a.instance < b.instance;
    });
    std::stable_sort(s.items[1].begin(), s.items[1].end(),
                     [](const Item& a, const Item& b) { return a.distance > b.distance; });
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

    auto freeRun = s.freeParts.find(desc.partCount);
    if (freeRun != s.freeParts.end() && !freeRun->second.empty())
    {
        m.firstPart = freeRun->second.back();
        freeRun->second.pop_back();
    }
    else
    {
        m.firstPart = static_cast<uint32_t>(s.partRecords.rows.size());
        s.partRecords.resize(m.firstPart + desc.partCount);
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
        s.partRecords.mark(m.firstPart + p);
    }
    s.meshRecords.rows[index] = meshRecord(*desc.geometry);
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
    s.freeParts[m->partCount].push_back(m->firstPart);
    m->generation += 1;
    m->geometry = nullptr;
    std::vector<Part>().swap(m->parts);
    std::vector<Variant>().swap(m->variants);
    std::vector<Level>().swap(m->levels);
    std::vector<uint32_t>().swap(m->instances);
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
    // touchedFrame is kept: a slot freed and reused in one frame is already in the live list once.
    inst.movedFrame = 0;

    InstanceRecord& r = s.instanceRecords.rows[index];
    r = InstanceRecord{};
    writeColumns(r.transform, desc.transform);
    std::memcpy(r.previous, r.transform, sizeof(r.previous));
    r.mesh = desc.mesh.index;
    r.variant = desc.variant;
    r.opacity = desc.opacity;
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
    if (inst->movedFrame != s.frame)
    {
        // The first change this frame: what was drawn last is the previous transform.
        std::memcpy(r.previous, r.transform, sizeof(r.previous));
        inst->movedFrame = s.frame;
        s.moved.push_back(id.index);
    }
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
    s.items[0].clear();
    s.items[1].clear();
    s.changedTransforms = 0;
    s.uploadedBytes = 0;
    s.draws = 0;
    s.levelDraws = 0;
    s.triangles = 0;
}

void draw(gfx::CommandList& cmd, Bucket bucket)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device)
        return;
    if (!s.built)
    {
        s.built = true;
        settlePrevious();
        build();
        s.uploadedBytes += s.meshRecords.flush(*device);
        s.uploadedBytes += s.partRecords.flush(*device);
        s.uploadedBytes += s.instanceRecords.flush(*device);
    }
    std::vector<Item>& items = s.items[bucket == Bucket::transparent ? 1 : 0];
    if (items.empty() || !s.meshRecords.buffer || !s.partRecords.buffer || !s.instanceRecords.buffer)
    {
        items.clear();
        return;
    }

    const gfx::TransientAllocation table = device->transient(items.size() * sizeof(DrawRecord), 16);
    if (!table)
    {
        items.clear();
        return;  // logged by the graphics layer
    }
    DrawRecord* const records = static_cast<DrawRecord*>(table.data);
    for (size_t i = 0; i < items.size(); ++i)
        records[i] = DrawRecord{items[i].instance, items[i].part};

    const scene::FrameRef frame = scene::frame();
    const Push push{frame.buffer,
                    frame.offset,
                    device->descriptor(s.meshRecords.buffer),
                    device->descriptor(s.partRecords.buffer),
                    device->descriptor(s.instanceRecords.buffer),
                    device->descriptor(table.buffer),
                    static_cast<uint32_t>(table.offset),
                    material::buffer()};
    uint32_t pipeline = 0;
    uint32_t boundMesh = ~0u;
    for (uint32_t i = 0; i < items.size(); ++i)
    {
        const Item& item = items[i];
        if (item.pipeline.index != pipeline)
        {
            pipeline = item.pipeline.index;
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
    s.draws += static_cast<uint32_t>(items.size());
    items.clear();
}

void endFrame()
{
    State& s = state();
    s.last.meshes = s.liveMeshes;
    s.last.instances = s.liveInstances;
    s.last.live = static_cast<uint32_t>(s.touched.size());
    s.last.changedTransforms = s.changedTransforms;
    s.last.draws = s.draws;
    s.last.levelDraws = s.levelDraws;
    s.last.triangles = s.triangles;
    s.last.uploadedBytes = s.uploadedBytes;
    s.items[0].clear();
    s.items[1].clear();
    gfx::Device* const device = bridge::device();
    if (device)
    {
        device->addCount("gpuscene instances", s.last.instances);
        device->addCount("gpuscene live", s.last.live);
        device->addCount("gpuscene changed transforms", s.last.changedTransforms);
        device->addCount("gpuscene draws", s.last.draws);
        device->addCount("gpuscene level draws", s.last.levelDraws);
        device->addCount("gpuscene triangles", s.last.triangles);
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
}

Stats stats()
{
    return state().last;
}

} // namespace gpuscene
} // namespace rendvk
