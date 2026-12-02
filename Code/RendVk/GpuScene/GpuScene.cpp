// rend-rewrite M3.6, M3.9, M5.2: the GPU scene; see GpuScene.h.
#include "GpuScene.h"

#include "../D3D9Off/Bridge.h"
#include "../Material/Foliage.h"
#include "../Material/Standard.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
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
    uint32_t indexBuffer;   // that block, as a bindless buffer index (blended.slang reads it)
    float scale[4];     // position x, y, z, texture coordinates
    AttributeRecord position;
    AttributeRecord normal;
    AttributeRecord tangent;
    AttributeRecord texcoord[kTexcoordSets];
    AttributeRecord joints;
    AttributeRecord jointWeights;
    AttributeRecord textureTransform;
    AttributeRecord foliage;  // M5.4: wind weights and the vertex's occlusion
};
static_assert(sizeof(MeshRecord) == 272, "MeshRecord matches meshscene.slang");

struct PartRecord
{
    uint32_t mesh;
    uint32_t material;  // the instance's row address in the material buffer
    uint32_t firstIndex;
    uint32_t indexCount;
    int32_t vertexOffset;
    uint32_t bin;       // the opaque draws' bin (State::bins), or kNoBin
    uint32_t blendedModel;  // the model's function in the blended pipeline (addBlendedModel), or kNoBlended
    uint32_t flags;     // kPart*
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
// A part whose model has no function in the blended pipeline.
constexpr uint32_t kNoBlended = 0xFFFFFFFFu;
// PartRecord::flags (meshscene.slang).
constexpr uint32_t kPartBlended = 1u << 0;
constexpr uint32_t kPartTwoSided = 1u << 1;
// The part's material takes decals (M5.8, material::State::decals; never a blended part's).
constexpr uint32_t kPartDecals = 1u << 2;
// The part is not drawn into depth views (M6.5): blended, a water surface, or of a model without an
// entry for Scene.h's kDepthViewPass.
constexpr uint32_t kPartNoDepth = 1u << 3;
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
    float cull[4];       // Cull: radius, size, keep distance, fade band
    uint32_t flags;      // kFlag*
    float tint[3];       // linear RGB multiplier on the base colour (M5.6)
};
static_assert(sizeof(InstanceRecord) == 240, "InstanceRecord matches meshscene.slang and cull.slang");

// InstanceRecord::flags. The culling pass takes only the instances with kFlagCulled: shown and in the
// world layer; the others are free slots, hidden, or drawn from the CPU's overlay bucket.
constexpr uint32_t kFlagCulled = 1u << 0;
constexpr uint32_t kFlagCastsShadow = 1u << 1;
constexpr uint32_t kFlagHidden = 1u << 2;
// A row of a transient stream, written by its producer (Shaders/streamrecord.slang); culled only by
// its stream's dispatch.
constexpr uint32_t kFlagStream = 1u << 3;
// The instance takes world decals (M5.8, InstanceDesc::worldDecals), read by Shaders/decal.slang.
constexpr uint32_t kFlagWorldDecals = 1u << 4;
// The instance is settled (M6.7, GpuScene.h): the local views' cached faces draw it, the live ones
// draw it only when they have no cache.
constexpr uint32_t kFlagSettled = 1u << 5;
// The instance is also culled by its radius on screen in pixels (Cull::byPixels, M6.11).
constexpr uint32_t kFlagByPixels = 1u << 6;

// The data table holds the instances' joints and texture transforms, in runs of 16-byte rows.
struct DataRow
{
    float v[4];
};

// A joint: its transform and the one before it, as columns (InstanceRecord).
constexpr uint32_t kJointRows = 6;
// A texture transform: its two rows.
constexpr uint32_t kTextureTransformRows = 2;

// A draw: the instance and the part, read through the draw's first instance, and its dither
// window: the draw keeps the pixels whose dither value lies in [lo, hi) (Shaders/meshscene.slang,
// meshDithered); [0, 1) keeps them all.
struct DrawRecord
{
    uint32_t instance;
    uint32_t part;
    float lo;
    float hi;
};
static_assert(sizeof(DrawRecord) == 16, "DrawRecord matches meshscene.slang and cull.slang");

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
    uint32_t blendedValues;  // the blended pipeline: the sorted list's values (M5.9, quad draws)
    uint32_t pad[2];
};
static_assert(sizeof(Push) == 48, "Push matches meshscene.slang");

// Shaders/cull.slang, CullPush and CullConstants.
struct CullPush
{
    uint32_t constantsBuffer;
    uint32_t constantsOffset;
    uint32_t instanceCount;  // rows from firstRow, or a stream's capacity
    uint32_t firstRow;
    uint32_t streamCounts;   // a stream's dispatch: its count's buffer and offset; 0 for the registered rows
    uint32_t binBuffer;
    uint32_t streamCountOffset;
    uint32_t meshBuffer;
    uint32_t partBuffer;
    uint32_t instanceBuffer;
    uint32_t variantBuffer;
    uint32_t levelBuffer;
    uint32_t commandBuffer;
    uint32_t drawBuffer;
    uint32_t countBuffer;
    uint32_t statsOffset;
    uint32_t blendedRecords;
    uint32_t blendedKeys;
    uint32_t blendedValues;
    uint32_t blendedCapacity;
    // Byte offset in the count buffer of the visibility bits (M5.8): bit i of word i / 32 is set for
    // row i when it is drawn in the view. 0: not written (a stream's dispatch).
    uint32_t visibilityOffset;
    // The frame's listed local lights (M6.7): what none of them reaches goes to the unlit twins.
    // None for a depth view.
    scene::LightReach lights;
};
static_assert(sizeof(CullPush) == 100, "CullPush matches cull.slang");

// Shaders/sort.slang, SortPush.
struct SortPush
{
    uint32_t keysIn;
    uint32_t valuesIn;
    uint32_t keysOut;
    uint32_t valuesOut;
    uint32_t histogram;
    uint32_t countBuffer;
    uint32_t countOffset;
    uint32_t shift;
    uint32_t tiles;
    uint32_t records;
    uint32_t parts;
    uint32_t args;
};
static_assert(sizeof(SortPush) == 48, "SortPush matches sort.slang");

// The blended list's capacity: the transparent parts M5.1 counted (17 a frame at most) and the
// particles M5.9 adds (decision 7; M5.1 sized the sort for 64k keys). sort.slang sorts it in tiles
// of 1024 keys.
constexpr uint32_t kBlendedCapacity = 65536;
constexpr uint32_t kSortTileKeys = 1024;
constexpr uint32_t kSortTiles = kBlendedCapacity / kSortTileKeys;

struct CullConstants
{
    float planes[6][4];
    float camera[4];
    float lod[4];
    float view[4];  // the zoom, the range, the minimum radius on screen in pixels, unused
    float depth[4];  // M6.5: 1 for a depth view, its size scale, 1 for casters only, unused
};
static_assert(sizeof(CullConstants) == 160, "CullConstants matches cull.slang");

// Shaders/cull.slang, LocalPush, LocalCullLight and LocalCullFace (M6.7).
struct LocalPush
{
    uint32_t constantsBuffer;  // the lights from constantsOffset, the faces from facesOffset
    uint32_t constantsOffset;
    uint32_t lightCount;
    uint32_t instanceCount;
    uint32_t binBuffer;
    uint32_t meshBuffer;
    uint32_t partBuffer;
    uint32_t instanceBuffer;
    uint32_t variantBuffer;
    uint32_t levelBuffer;
    uint32_t commandBuffer;
    uint32_t drawBuffer;
    uint32_t countBuffer;
    uint32_t binCount;
    uint32_t space;          // one atlas's draws
    uint32_t droppedOffset;  // byte offset of the dropped count in the count buffer
    uint32_t facesOffset;
    float levelPixels;       // the largest projected error drawn
    uint32_t pad[2];
};
static_assert(sizeof(LocalPush) == 80, "LocalPush matches cull.slang");

struct LocalCullLight
{
    float position[4];  // xyz, range
    float params[4];    // level scale, nearest distance for the level, unused, unused
    uint32_t faces[4];  // first, count
    uint32_t excluded[kLocalExcluded];  // instance rows; ~0u none
};
static_assert(sizeof(LocalCullLight) == 64, "LocalCullLight matches cull.slang");

struct LocalCullFace
{
    float planes[6][4];
    uint32_t mode[4];  // target, LocalMode
};
static_assert(sizeof(LocalCullFace) == 112, "LocalCullFace matches cull.slang");

// A bin's run of the draw buffers: its first draw and its space; its unlit twin (M6.7, kNoBin for
// none), where the culling sends the draws no listed light reaches.
struct BinRecord
{
    uint32_t first;
    uint32_t space;
    uint32_t unlit;
    uint32_t pad;
};
static_assert(sizeof(BinRecord) == 16, "BinRecord matches cull.slang (kBinBytes)");

// The culling pass's statistics, as cull.slang writes them after the bins' counts.
struct GpuStats
{
    uint32_t visible;
    uint32_t draws;
    uint32_t levelDraws;
    uint32_t triangles;
    uint32_t fading;
    uint32_t crossfades;
    uint32_t blended;         // blended draws written; the blended list's length (sort.slang)
    uint32_t blendedDropped;  // past the list's capacity
};
// Where the blended list's length lies in the statistics.
constexpr uint32_t kBlendedCountOffset = 24;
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
    // Its geometries (Part::geometry, M5.12), the first its own, and the row of the mesh table each
    // is described in: the mesh's own index for the first, slots of the mesh table that no mesh
    // holds for the others (State::freeMeshes gets them back with the mesh).
    std::vector<const mesh::Geometry*> geometries;
    std::vector<uint32_t> geometryRows;
    uint32_t firstPart = 0;
    uint32_t partCount = 0;
    uint32_t firstVariant = 0;  // rows of the variant and level tables
    uint32_t firstLevel = 0;
    // The opaque bin of each part, and for each variant the most parts it can draw in each bin in
    // one frame: any of its forms (its own parts, each level), or two neighbouring forms while it
    // crosses from one to the other. What an instance of it adds to a bin's space.
    std::vector<uint32_t> bins;
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> variantBins;
    bool binQueued = false;   // in State::rebin
    std::vector<Part> parts;  // the parts' materials as handed over
    std::vector<Variant> variants;
    std::vector<Level> levels;
    std::vector<uint32_t> instances;  // live instances of the mesh
    std::vector<uint32_t> streams;    // its live streams (State::streams)
    std::string name;
};

// A transient stream (GpuScene.h): its rows of the instance table, the variants its writer may
// write and its writer. Since M5.6 a stream lists several variants, of one mesh or several; it adds
// its capacity times the most parts any of them puts in a bin to that bin's capacity, and keeps what
// it added (`counted`) so it can take exactly that away again when one of its meshes is binned anew.
struct Stream
{
    uint32_t generation = 0;  // odd while alive
    std::vector<std::pair<uint32_t, uint32_t>> variants;  // (mesh index, variant)
    std::vector<uint32_t> meshes;                         // the distinct meshes of `variants`
    std::vector<std::pair<uint32_t, uint32_t>> counted;   // (bin, parts per row) added to the bins
    uint32_t firstRow = 0;
    uint32_t capacity = 0;
    StreamWriter writer = nullptr;
    void* user = nullptr;
    bool binned = false;  // its capacity counts in the bins' capacities
    std::string name;
};

constexpr uint32_t kNoSlot = 0xFFFFFFFFu;

struct Instance
{
    uint32_t generation = 0;  // odd while alive
    uint32_t mesh = 0;
    uint32_t slotInMesh = 0;  // index in its mesh's instances
    uint32_t variant = 0;
    float opacity = 1.0f;
    Baked baked;
    Layer layer = Layer::world;
    bool hidden = false;
    bool shown = false;             // alive and not hidden, as State::shownInstances counts it
    bool binned = false;            // its variant's bins count in the bins' capacities
    uint32_t overlaySlot = kNoSlot;      // index in State::overlaySet
    uint64_t movedFrame = 0;  // the frame its transform or a joint was last set to a new value
    // Settling (M6.7): when it was added or last moved (State::now), whether it is settled, its index
    // in State::movers while it is not, and whether a cache of settled casters holds it.
    double movedAt = 0.0;
    bool settled = false;
    uint32_t moverSlot = kNoSlot;
    bool cachedCaster = false;
};

// The opaque draws that share a pipeline and an index buffer, drawn with one indirect draw. Bins
// are made as pipelines and index buffers are met and kept until the device's release. A bin's
// capacity is the most draws its instances can write in a frame, kept with the scene's changes;
// its space, a run of the draw buffers at least that long, changes only when the bins are laid out
// again (layoutBins). A bin of cut-out surfaces draws twice: depth only in the cut-out prepass
// (`prepass`), then shaded against that depth (`pipeline`, Scene.h, kCutoutShadePass). A water bin
// (M5.11) is drawn by the water pass alone: shaded (`pipeline`, kWaterPass), then its depth
// (`prepass`, kWaterDepthPass).
struct Bin
{
    gfx::Pipeline pipeline;
    gfx::Pipeline prepass;  // null for a bin without a prepass; a water bin's depth stamp
    gfx::Pipeline depth;    // the depth views' (M6.5, Scene.h kDepthViewPass); null: not drawn there
    gfx::Pipeline local;    // the local views' (M6.7, Scene.h kLocalDepthPass); null: not drawn there
    // M6.7: the bin of the same draws with the pipeline that leaves the local lights out (Scene.h,
    // kUnlitPass), kNoBin for none; the twin has the space of its bin, which counts the capacity, and
    // is drawn in the camera's view only (it has no depth or local pipeline).
    uint32_t unlit = 0xFFFFFFFFu;
    bool twin = false;  // this bin is another's unlit twin
    gfx::Buffer indices;
    // A water bin (M5.11): drawn by the water pass only (Bucket::water with `pipeline`,
    // Bucket::waterDepth with `prepass`), never with the opaque bucket.
    bool water = false;
    uint32_t capacity = 0;
    uint32_t first = 0;
    uint32_t space = 0;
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
    const mesh::Geometry* geometry;  // the part's
    uint32_t instance;
    uint32_t part;
    float distance;
    bool ownView = false;  // an overlayView instance's: drawn with the overlay's frame constants
    float lo = 0.0f;       // the dither window (DrawRecord)
    float hi = 1.0f;
};

// What the culling pass writes for one view (cullView): its opaque draws, laid out as the scene's bins
// (their space, shared by every view, kept with the scene's changes), their counts and the
// statistics, and for the camera its blended list with its sort and draws.
struct ViewOutput
{
    GrowBuffer commands{"gpuscene draws", gfx::BufferUsage::storage | gfx::BufferUsage::indirect};
    GrowBuffer drawRecords{"gpuscene draw records", gfx::BufferUsage::storage};
    GrowBuffer counts{"gpuscene counts", gfx::BufferUsage::storage | gfx::BufferUsage::indirect};
    gfx::Buffer statsReadback[kStatsRing];  // the statistics, then the visibility bits
    uint64_t statsReadbackSize[kStatsRing] = {};
    uint32_t statsWords[kStatsRing] = {};   // the visibility words each readback holds
    uint64_t statsFrame[kStatsRing] = {};  // the frame each readback holds; 0 for none
    uint64_t statsOffset = 0;              // of the statistics in the count buffer
    uint32_t visibilityWords = 0;          // after the statistics in the count buffer (M5.8)
    std::vector<uint32_t> visibility;      // read back with the statistics: the frame's bits
    uint64_t visibilityFrame = 0;          // the frame they are from; 0 for none
    gfx::Buffer blendedRecords;
    gfx::Buffer blendedKeys[2];
    gfx::Buffer blendedValues[2];
    gfx::Buffer sortHistogram;
    gfx::Buffer blendedArgs;
    bool culled = false;        // the culling pass ran for it this frame
    bool blendedReady = false;  // its blended list is sorted and its draws written
    GpuStats gpu{};             // read back, a frame up to three frames old

    void release(gfx::Device* device)
    {
        commands.release(device);
        drawRecords.release(device);
        counts.release(device);
        gfx::Buffer* const buffers[] = {&statsReadback[0], &statsReadback[1], &statsReadback[2], &blendedRecords,
                                        &blendedKeys[0], &blendedKeys[1], &blendedValues[0], &blendedValues[1],
                                        &sortHistogram, &blendedArgs};
        static_assert(kStatsRing == 3, "ViewOutput::release lists the readbacks");
        for (gfx::Buffer* b : buffers)
        {
            if (device)
                device->destroy(*b);
            *b = gfx::Buffer();
        }
        for (uint64_t& f : statsFrame)
            f = 0;
        for (uint64_t& n : statsReadbackSize)
            n = 0;
        visibility.clear();
        visibilityFrame = 0;
        culled = blendedReady = false;
    }
};

// What the local views' culling pass writes (M6.7): for each atlas, the draws of every face laid out
// as the scene's bins with kLocalSpace times their space (a caster may draw into several faces), their
// counts, and the draws dropped for want of space, read back like the statistics.
constexpr uint32_t kLocalSpace = 8;
struct LocalOutput
{
    GrowBuffer commands{"gpuscene local draws", gfx::BufferUsage::storage | gfx::BufferUsage::indirect};
    GrowBuffer drawRecords{"gpuscene local draw records", gfx::BufferUsage::storage};
    GrowBuffer counts{"gpuscene local counts", gfx::BufferUsage::storage | gfx::BufferUsage::indirect};
    gfx::Buffer readback[kStatsRing];
    uint64_t readbackFrame[kStatsRing] = {};
    uint64_t droppedOffset = 0;  // of the dropped count in the count buffer
    uint32_t binCount = 0;       // the bins when it was culled
    uint32_t space = 0;          // one atlas's draws
    uint32_t dropped = 0;        // read back
    bool culled = false;

    void release(gfx::Device* device)
    {
        commands.release(device);
        drawRecords.release(device);
        counts.release(device);
        for (uint32_t i = 0; i < kStatsRing; ++i)
        {
            if (device)
                device->destroy(readback[i]);
            readback[i] = gfx::Buffer();
            readbackFrame[i] = 0;
        }
        culled = false;
        dropped = 0;
    }
};

struct State
{
    // setMinPixels; BF2_REND_VK_CULL_PIXELS sets it at start-up, to tune it.
    float minPixels = [] {
        const char* env = std::getenv("BF2_REND_VK_CULL_PIXELS");
        const float v = env ? float(std::atof(env)) : 0.0f;
        return v > 0.0f ? v : 2.0f;
    }();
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

    uint32_t shownInstances = 0;
    std::vector<Stream> streams;
    std::vector<uint32_t> freeStreams;
    uint32_t liveStreams = 0;
    uint32_t streamRows = 0;
    gfx::Buffer streamCounts;  // a word per stream, zeroed each frame before the writers run
    uint32_t streamCountsCapacity = 0;

    uint64_t frame = 1;
    bool built = false;  // the frame's buckets are built
    std::vector<uint32_t> moved;      // instances whose transform changed this frame
    std::vector<uint32_t> movedLast;  // and last frame
    // The shown instances the CPU draws: the overlay instances.
    std::vector<uint32_t> overlaySet;
    std::vector<Item> overlay;        // the overlay bucket: opaque, then transparent back to front

    // The sort's pipelines (sort.slang) and the one blended pipeline (blended.slang); each model's
    // function in it (addBlendedModel).
    gfx::Pipeline sortCount, sortScan, sortScatter, sortEmit;
    gfx::Pipeline blendedPipeline;
    std::map<material::ModelId, uint32_t> blendedModels;
    std::vector<material::ModelId> blendedLogged;  // models without one, logged once
    std::vector<material::ModelId> depthLogged;    // models without a depth view entry (M6.5)

    // The opaque bins, by the pipeline and index buffer they draw with; the bin records the culling
    // pass reads; the bins with a capacity, in pipeline order (drawOrder). Meshes whose parts need
    // binning (State::rebin), and the bins' capacities rebuilt from every instance after a release.
    std::vector<Bin> bins;
    std::map<std::pair<uint32_t, std::pair<uint32_t, uint32_t>>, uint32_t> binIndex;
    Table<BinRecord> binRecords{"gpuscene bins"};
    std::vector<uint32_t> drawOrder;
    std::vector<uint32_t> waterOrder;  // the water bins with a capacity (M5.11), in pipeline order
    bool waterReady = false;           // the culling pass wrote the camera's draws this frame
    std::vector<uint32_t> rebin;
    bool rebuildBins = false;
    bool binsChanged = true;  // capacities changed since drawOrder and the layout were checked
    uint32_t binSpace = 0;    // the draw buffers' length in draws
    gfx::Pipeline cullPipeline;
    // What the culling pass writes for each view: the camera's, then the depth views' (M6.5).
    std::vector<ViewOutput> views = std::vector<ViewOutput>(1);
    std::vector<DepthView> depthViews;  // the frame's (setDepthViews)
    // The quad writer (setQuadWriter, M5.9) and the overlay's blended list, which holds its quads
    // alone (its statistics at offset 0 of its count buffer).
    QuadWriter quadWriter = nullptr;
    void* quadUser = nullptr;
    ViewOutput overlayQuads;

    // Settling (M6.7): the frame's time in seconds, the instances not settled, and the caster changes
    // since takeCasterChanges.
    double now = 0.0;
    std::vector<uint32_t> movers;
    std::vector<Sphere> casterChanges;
    // The local views (M6.7): the frame's (setLocalViews) and what their culling pass writes.
    std::vector<LocalLight> localLights;
    std::vector<LocalFace> localFaces;
    LocalOutput local;
    gfx::Pipeline localPipeline;

    uint32_t changedTransforms = 0;
    uint32_t changedJoints = 0;
    uint64_t uploadedBytes = 0;
    uint32_t transparentDraws = 0;  // blended pipeline draws issued this frame
    uint32_t overlayDraws = 0;
    uint32_t indirectDraws = 0;  // bins drawn this frame, the prepass's included
    uint32_t prepassBins = 0;    // bins drawn in the cut-out prepass this frame
    uint32_t binDraws = 0;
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

// The open dry run (beginDryRun): its report, or null.
DryRunReport g_dryRun = nullptr;
void* g_dryRunUser = nullptr;

// The changes made so far (changeCount).
uint64_t g_changes = 0;

// Called by every change where it would change something. In a dry run, reports that `what` of the
// instance would change and returns true: the caller then changes nothing. Otherwise counts the
// change and returns false.
bool dry(InstanceId id, const char* what)
{
    if (!g_dryRun)
    {
        ++g_changes;
        return false;
    }
    g_dryRun(id, what, g_dryRunUser);
    return true;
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
    r.foliage = attribute(g, mesh::Usage::foliage, 0);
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

void refresh(uint32_t index);
void placeIn(std::vector<uint32_t>& set, uint32_t Instance::*slotOf, uint32_t index, bool in);

// The sphere around what instance `index` draws (GpuScene.h, sphere), from its record as the CPU
// holds it.
Sphere sphereOf(uint32_t index)
{
    State& s = state();
    const Instance& inst = s.instances[index];
    const InstanceRecord& r = s.instanceRecords.rows[index];
    Sphere out;
    float centre[3], reach[3];
    if (r.boundsMin[3] != 0.0f)
    {
        for (int i = 0; i < 3; ++i)
        {
            centre[i] = 0.5f * (r.boundsMin[i] + r.boundsMax[i]);
            reach[i] = 0.5f * (r.boundsMax[i] - r.boundsMin[i]);
        }
    }
    else
    {
        const Mesh& m = s.meshes[inst.mesh];
        if (inst.variant >= m.variants.size())
        {
            for (int i = 0; i < 3; ++i)
                out.centre[i] = r.transform[i][3];
            return out;
        }
        const Variant& v = m.variants[inst.variant];
        float local[3], extent[3];
        for (int i = 0; i < 3; ++i)
        {
            local[i] = 0.5f * (v.boundsMin[i] + v.boundsMax[i]);
            extent[i] = 0.5f * (v.boundsMax[i] - v.boundsMin[i]);
        }
        for (int j = 0; j < 3; ++j)
        {
            const float* const c = r.transform[j];
            centre[j] = c[0] * local[0] + c[1] * local[1] + c[2] * local[2] + c[3];
            reach[j] = std::fabs(c[0]) * extent[0] + std::fabs(c[1]) * extent[1] + std::fabs(c[2]) * extent[2];
        }
    }
    std::memcpy(out.centre, centre, sizeof(centre));
    out.radius = std::sqrt(reach[0] * reach[0] + reach[1] * reach[1] + reach[2] * reach[2]);
    return out;
}

// Whether instance `index` casts shadows from the world layer now: shown there, casting.
bool isCaster(uint32_t index)
{
    State& s = state();
    const Instance& inst = s.instances[index];
    return isAlive(inst.generation) && !inst.hidden && inst.layer == Layer::world &&
           (s.instanceRecords.rows[index].flags & kFlagCastsShadow) != 0;
}

// Brings Instance::cachedCaster up to date (M6.7): an instance that a cache of settled casters holds
// (settled, a caster) or no longer holds records a change with its sphere.
void noteCaster(uint32_t index)
{
    State& s = state();
    Instance& inst = s.instances[index];
    const bool cached = inst.settled && isCaster(index);
    if (cached == inst.cachedCaster)
        return;
    inst.cachedCaster = cached;
    s.casterChanges.push_back(sphereOf(index));
}

// Makes instance `index` a mover (M6.7): not settled from now on until it holds still again.
void unsettle(uint32_t index)
{
    State& s = state();
    Instance& inst = s.instances[index];
    inst.movedAt = s.now;
    placeIn(s.movers, &Instance::moverSlot, index, true);
    if (!inst.settled)
        return;
    inst.settled = false;
    InstanceRecord& r = s.instanceRecords.rows[index];
    r.flags &= ~kFlagSettled;
    s.instanceRecords.mark(index);
    noteCaster(index);
}

// Settles the movers that have held still long enough (M6.7).
void settleMovers()
{
    State& s = state();
    for (size_t i = s.movers.size(); i > 0; --i)
    {
        if (i > s.movers.size())
            continue;
        const uint32_t index = s.movers[i - 1];
        Instance& inst = s.instances[index];
        if (isAlive(inst.generation) && s.now - inst.movedAt < kSettleSeconds)
            continue;
        placeIn(s.movers, &Instance::moverSlot, index, false);
        if (!isAlive(inst.generation))
            continue;
        inst.settled = true;
        InstanceRecord& r = s.instanceRecords.rows[index];
        r.flags |= kFlagSettled;
        s.instanceRecords.mark(index);
        noteCaster(index);
    }
}

void dropInstance(uint32_t index)
{
    State& s = state();
    dropData(index);
    placeIn(s.movers, &Instance::moverSlot, index, false);
    Instance& inst = s.instances[index];
    inst.hidden = true;  // leaves the bins and the CPU's sets
    refresh(index);
    InstanceRecord& r = s.instanceRecords.rows[index];
    r.flags = 0;
    s.instanceRecords.mark(index);
    Mesh& m = s.meshes[inst.mesh];
    const uint32_t last = m.instances.back();
    m.instances[inst.slotInMesh] = last;
    s.instances[last].slotInMesh = inst.slotInMesh;
    m.instances.pop_back();
    inst.generation += 1;  // even: free
    inst.baked = Baked();
    inst.settled = false;
    inst.cachedCaster = false;
    s.freeInstances.push_back(index);
    if (--s.liveInstances == 0)
        logf("empty: %u meshes, 0 instances", s.liveMeshes);
}

void countStream(Stream& st, bool add);

// Removes a stream: its capacity leaves the bins, and its rows, cleared, become free instance slots.
void dropStream(uint32_t index)
{
    State& s = state();
    Stream& st = s.streams[index];
    if (st.binned)
        countStream(st, false);
    for (uint32_t mi : st.meshes)
    {
        std::vector<uint32_t>& list = s.meshes[mi].streams;
        list.erase(std::find(list.begin(), list.end(), index));
    }
    // The rows go to the front of the free list (since M5.6), which addInstance takes from the back,
    // so they stay one run for the next stream (as at a level reload) while other slots are free.
    std::vector<uint32_t> rows;
    rows.reserve(st.capacity);
    for (uint32_t row = st.firstRow; row < st.firstRow + st.capacity; ++row)
    {
        s.instanceRecords.rows[row] = InstanceRecord{};
        s.instanceRecords.mark(row);
        rows.push_back(row);
    }
    s.freeInstances.insert(s.freeInstances.begin(), rows.begin(), rows.end());
    s.streamRows -= st.capacity;
    --s.liveStreams;
    logf("stream %s removed (%u rows)", st.name.c_str(), st.capacity);
    st.generation += 1;  // even: free
    st.writer = nullptr;
    st.user = nullptr;
    st.binned = false;
    st.variants.clear();
    st.meshes.clear();
    st.counted.clear();
    st.name.clear();
    s.freeStreams.push_back(index);
}

// The largest projected error, in pixels, at which a coarser level is drawn.
constexpr float kLevelPixels = 1.0f;
// The crossfade into a coarser level: from an error of (1 + band) times kLevelPixels down to
// kLevelPixels, the instance draws both levels, dithered by their weights (cull.slang).
constexpr float kCrossfadeBand = 0.5f;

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
    p.scale = scene::pixelScale(view, &p.perspective);
    p.nearPlane = view.nearPlane > 0.0f ? view.nearPlane : 0.01f;
    return p;
}

// The bin of opaque draws with this pipeline and index buffer, made at first sight. `depth` is its
// pipeline in the depth views (M6.5), which follows from `pipeline`'s model and state.
uint32_t binOf(gfx::Pipeline pipeline, gfx::Pipeline prepass, gfx::Buffer indices, gfx::Pipeline depth,
               bool water = false, gfx::Pipeline local = gfx::Pipeline())
{
    State& s = state();
    const auto key = std::make_pair(pipeline.index, std::make_pair(indices.index, indices.generation));
    auto found = s.binIndex.find(key);
    if (found != s.binIndex.end())
    {
        s.bins[found->second].depth = depth;
        s.bins[found->second].local = local;
        return found->second;
    }
    const uint32_t bin = static_cast<uint32_t>(s.bins.size());
    Bin b;
    b.pipeline = pipeline;
    b.prepass = prepass;
    b.depth = depth;
    b.local = local;
    b.indices = indices;
    b.water = water;
    s.bins.push_back(b);
    s.binIndex.emplace(key, bin);
    return bin;
}

// Gives bin `bin` its unlit twin (M6.7): the bin of the same index buffer and prepass with `unlit`,
// made at first sight. A null `unlit` leaves the bin as it is.
void setUnlitTwin(uint32_t bin, gfx::Pipeline unlit)
{
    State& s = state();
    if (!unlit)
        return;
    const gfx::Buffer indices = s.bins[bin].indices;
    const auto key = std::make_pair(unlit.index, std::make_pair(indices.index, indices.generation));
    auto found = s.binIndex.find(key);
    uint32_t twin;
    if (found != s.binIndex.end())
        twin = found->second;
    else
    {
        twin = static_cast<uint32_t>(s.bins.size());
        Bin t;
        t.pipeline = unlit;
        t.prepass = s.bins[bin].prepass;
        t.indices = indices;
        t.twin = true;
        s.bins.push_back(t);
        s.binIndex.emplace(key, twin);
    }
    if (s.bins[bin].unlit != twin)
    {
        s.bins[bin].unlit = twin;
        s.binsChanged = true;
    }
}

// Adds `times` instances' worth (negative: takes away) of what an instance of variant `variant` of
// `m` can draw in each bin to the bins' capacities.
void countBins(const Mesh& m, uint32_t variant, int64_t times)
{
    State& s = state();
    if (variant >= m.variantBins.size())
        return;
    for (const auto& n : m.variantBins[variant])
    {
        Bin& bin = s.bins[n.first];
        bin.capacity = static_cast<uint32_t>(int64_t(bin.capacity) + int64_t(n.second) * times);
    }
    if (!m.variantBins[variant].empty())
        s.binsChanged = true;
}

// Adds a stream's worth to the bins' capacities (its capacity times, for each bin, the most parts any
// of its variants can draw there), from its meshes' current bins, or takes away what it added.
void countStream(Stream& st, bool add)
{
    State& s = state();
    if (!add)
    {
        for (const auto& n : st.counted)
        {
            Bin& bin = s.bins[n.first];
            bin.capacity = static_cast<uint32_t>(int64_t(bin.capacity) - int64_t(n.second) * st.capacity);
        }
        if (!st.counted.empty())
            s.binsChanged = true;
        st.counted.clear();
        st.binned = false;
        return;
    }
    std::map<uint32_t, uint32_t> most;
    for (const auto& v : st.variants)
    {
        const Mesh& m = s.meshes[v.first];
        if (v.second >= m.variantBins.size())
            continue;
        for (const auto& n : m.variantBins[v.second])
            most[n.first] = std::max(most[n.first], n.second);
    }
    st.counted.assign(most.begin(), most.end());
    for (const auto& n : st.counted)
    {
        Bin& bin = s.bins[n.first];
        bin.capacity = static_cast<uint32_t>(int64_t(bin.capacity) + int64_t(n.second) * st.capacity);
    }
    if (!st.counted.empty())
        s.binsChanged = true;
    st.binned = true;
}

// Puts instance `index` in `set` or takes it out, keeping its index there in `slotOf`.
void placeIn(std::vector<uint32_t>& set, uint32_t Instance::*slotOf, uint32_t index, bool in)
{
    std::vector<Instance>& all = state().instances;
    uint32_t& slot = all[index].*slotOf;
    if (in == (slot != kNoSlot))
        return;
    if (in)
    {
        slot = static_cast<uint32_t>(set.size());
        set.push_back(index);
        return;
    }
    const uint32_t last = set.back();
    set[slot] = last;
    all[last].*slotOf = slot;
    set.pop_back();
    slot = kNoSlot;
}

// Brings the instance's place in the scene's sets up to date with its state: whether its variant
// counts in the bins (shown, in the world), whether the CPU draws it (shown overlay instances), and
// its flags for the culling pass. Called after every change to what decides them.
void refresh(uint32_t index)
{
    State& s = state();
    Instance& inst = s.instances[index];
    const Mesh& m = s.meshes[inst.mesh];
    const bool alive = isAlive(inst.generation);
    const bool shown = alive && !inst.hidden;
    const bool world = shown && inst.layer == Layer::world;
    const bool binned = world;
    if (binned != inst.binned)
    {
        countBins(m, inst.variant, binned ? 1 : -1);
        inst.binned = binned;
    }
    placeIn(s.overlaySet, &Instance::overlaySlot, index, shown && !world);
    if (shown != inst.shown)
    {
        inst.shown = shown;
        if (shown)
            ++s.shownInstances;
        else
            --s.shownInstances;
    }

    InstanceRecord& r = s.instanceRecords.rows[index];
    uint32_t flags = r.flags & (kFlagCastsShadow | kFlagWorldDecals | kFlagSettled | kFlagByPixels);
    if (world)
        flags |= kFlagCulled;
    if (!shown)
        flags |= kFlagHidden;
    if (flags != r.flags)
    {
        r.flags = flags;
        s.instanceRecords.mark(index);
    }
    noteCaster(index);
}

// Brings the mesh's part records up to date with its materials: each part's material address and
// its opaque bin, the pipeline its material calls for and the mesh's index buffer; a blended part
// goes to no bin and marks the mesh for the transparent bucket. The variants' bin counts are
// counted again, and the capacities of the bins its binned instances count in follow. Returns false
// when a part's pipeline is not made yet, so the mesh is binned again later.
bool binParts(Mesh& m, uint32_t meshIndex)
{
    State& s = state();
    for (uint32_t i : m.instances)
        if (s.instances[i].binned)
            countBins(m, s.instances[i].variant, -1);
    for (uint32_t i : m.streams)
        if (s.streams[i].binned)
            countStream(s.streams[i], false);
    bool complete = true;
    for (uint32_t p = 0; p < m.partCount; ++p)
    {
        const Part& part = m.parts[p];
        const uint32_t address = material::address(part.material);
        uint32_t bin = kNoBin;
        uint32_t blendedModel = kNoBlended;
        uint32_t flags = 0;
        if (part.indexCount && address != ~0u)
        {
            const material::State ps = material::state(part.material);
            const material::ModelId model = material::model(part.material);
            const auto found = s.blendedModels.find(model);
            if (found != s.blendedModels.end())
                blendedModel = found->second;
            if (ps.twoSided)
                flags |= kPartTwoSided;
            if (ps.decals && ps.alpha != material::AlphaMode::blended)
                flags |= kPartDecals;
            if (ps.alpha == material::AlphaMode::blended)
            {
                flags |= kPartBlended | kPartNoDepth;
                if (blendedModel == kNoBlended &&
                    std::find(s.blendedLogged.begin(), s.blendedLogged.end(), model) == s.blendedLogged.end())
                {
                    s.blendedLogged.push_back(model);
                    const char* const name = material::modelName(model);
                    logf("model %s has no function in the blended pipeline; its blended parts are not drawn "
                         "(logged once)", name ? name : "?");
                }
            }
            else if (material::hasEntry(model, scene::kWaterPass))
            {
                // A water surface (M5.11): a bin the water pass draws, shaded and then its depth.
                const gfx::Pipeline pipeline = material::pipeline(model, scene::kWaterPass, ps);
                const gfx::Pipeline depth = material::pipeline(model, scene::kWaterDepthPass, ps);
                if (pipeline && depth)
                    bin = binOf(pipeline, depth, m.geometries[part.geometry]->indices.buffer, gfx::Pipeline(), true);
                else
                    complete = false;
                flags |= kPartNoDepth;
            }
            else
            {
                // A cut-out part draws in the prepass when its model has entries for it.
                gfx::Pipeline pipeline, prepass;
                if (ps.alpha == material::AlphaMode::cutout && material::hasEntry(model, scene::kCutoutDepthPass))
                {
                    prepass = material::pipeline(model, scene::kCutoutDepthPass, ps);
                    if (prepass)
                        pipeline = material::pipeline(model, scene::kCutoutShadePass, ps);
                    if (!pipeline)
                        prepass = gfx::Pipeline();
                }
                if (!pipeline)
                    pipeline = material::pipeline(model, scene::kMaterialPass, ps);
                // Its pipeline in the depth views (M6.5), when its model has an entry for them.
                gfx::Pipeline depth;
                if (material::hasEntry(model, scene::kDepthViewPass))
                    depth = material::pipeline(model, scene::kDepthViewPass, ps);
                if (!depth)
                {
                    flags |= kPartNoDepth;
                    if (std::find(s.depthLogged.begin(), s.depthLogged.end(), model) == s.depthLogged.end())
                    {
                        s.depthLogged.push_back(model);
                        const char* const name = material::modelName(model);
                        logf("model %s has no depth view entry; its parts are not drawn into depth views "
                             "(logged once)", name ? name : "?");
                    }
                }
                // And in the local views (M6.7).
                gfx::Pipeline local;
                if (depth && material::hasEntry(model, scene::kLocalDepthPass))
                    local = material::pipeline(model, scene::kLocalDepthPass, ps);
                // Without the local lights (M6.7), where the model gives the entry.
                gfx::Pipeline unlit;
                const char* const unlitPass = prepass ? scene::kCutoutShadeUnlitPass : scene::kUnlitPass;
                if (pipeline && material::hasEntry(model, unlitPass))
                {
                    unlit = material::pipeline(model, unlitPass, ps);
                    if (!unlit)
                        complete = false;
                }
                if (pipeline)
                {
                    bin = binOf(pipeline, prepass, m.geometries[part.geometry]->indices.buffer, depth, false, local);
                    setUnlitTwin(bin, unlit);
                }
                else
                    complete = false;
            }
        }
        const uint32_t row = m.firstPart + p;
        PartRecord& r = s.partRecords.rows[row];
        if ((address != ~0u && r.material != address) || r.bin != bin || r.blendedModel != blendedModel ||
            r.flags != flags)
        {
            if (address != ~0u)
                r.material = address;
            r.bin = bin;
            r.blendedModel = blendedModel;
            r.flags = flags;
            s.partRecords.mark(row);
        }
        m.bins[p] = bin;
    }

    // Each form's parts per bin; a variant's count in a bin is the most of any form, or of two
    // neighbouring forms together (the crossfade draws both).
    m.variantBins.assign(m.variants.size(), {});
    std::map<uint32_t, uint32_t> most, form, previous;
    auto countForm = [&](uint32_t firstPart, uint32_t partCount) {
        form.clear();
        for (uint32_t p = firstPart; p < firstPart + partCount; ++p)
            if (m.bins[p] != kNoBin)
                ++form[m.bins[p]];
        for (const auto& n : form)
            most[n.first] = std::max(most[n.first], n.second + (previous.count(n.first) ? previous[n.first] : 0u));
        for (const auto& n : previous)
            most[n.first] = std::max(most[n.first], n.second + (form.count(n.first) ? form[n.first] : 0u));
        previous.swap(form);
    };
    for (size_t v = 0; v < m.variants.size(); ++v)
    {
        const Variant& variant = m.variants[v];
        most.clear();
        previous.clear();
        countForm(variant.firstPart, variant.partCount);
        for (uint32_t l = 0; l < variant.levelCount; ++l)
        {
            const Level& level = m.levels[variant.firstLevel + l];
            countForm(level.firstPart, level.partCount);
        }
        m.variantBins[v].assign(most.begin(), most.end());
    }
    for (uint32_t i : m.instances)
        if (s.instances[i].binned)
            countBins(m, s.instances[i].variant, 1);
    for (uint32_t i : m.streams)
        countStream(s.streams[i], true);
    (void)meshIndex;
    return complete;
}

// Queues the mesh for binParts at the next cull.
void queueBin(Mesh& m, uint32_t meshIndex)
{
    if (m.binQueued)
        return;
    m.binQueued = true;
    state().rebin.push_back(meshIndex);
}

// Lays the bins out again in the draw buffers when one has outgrown its space or the space is four
// times what the bins need: each bin's space its capacity rounded up to a power of two (at least
// 64), so a bin that grows a little keeps its place. Writes the bin records and the draw order.
void layoutBins()
{
    State& s = state();
    if (!s.binsChanged)
        return;
    s.binsChanged = false;
    // An unlit twin takes any of its bin's draws: its bin's capacity (M6.7).
    for (const Bin& b : s.bins)
        if (b.unlit != kNoBin)
            s.bins[b.unlit].capacity = b.capacity;
    uint64_t needed = 0;
    bool outgrown = s.binRecords.rows.size() != s.bins.size();
    for (const Bin& b : s.bins)
    {
        needed += b.capacity;
        if (b.capacity > b.space)
            outgrown = true;
    }
    if (outgrown || uint64_t(s.binSpace) > 4 * needed + 4096)
    {
        uint32_t first = 0;
        s.binRecords.resize(static_cast<uint32_t>(s.bins.size()));
        for (uint32_t b = 0; b < s.bins.size(); ++b)
        {
            Bin& bin = s.bins[b];
            uint32_t space = 0;
            if (bin.capacity)
            {
                space = 64;
                while (space < bin.capacity)
                    space *= 2;
            }
            bin.first = first;
            bin.space = space;
            first += space;
            s.binRecords.rows[b] = BinRecord{bin.first, bin.space, bin.unlit, 0u};
            s.binRecords.mark(b);
        }
        s.binSpace = first;
    }
    // A twin given since the last layout.
    for (uint32_t b = 0; b < s.bins.size(); ++b)
        if (s.binRecords.rows[b].unlit != s.bins[b].unlit)
        {
            s.binRecords.rows[b].unlit = s.bins[b].unlit;
            s.binRecords.mark(b);
        }
    s.drawOrder.clear();
    s.waterOrder.clear();
    for (uint32_t b = 0; b < s.bins.size(); ++b)
        if (s.bins[b].capacity)
            (s.bins[b].water ? s.waterOrder : s.drawOrder).push_back(b);
    const auto byPipeline = [&s](uint32_t a, uint32_t b) {
        return s.bins[a].pipeline.index != s.bins[b].pipeline.index ? s.bins[a].pipeline.index < s.bins[b].pipeline.index
                                                                      : a < b;
    };
    std::sort(s.drawOrder.begin(), s.drawOrder.end(), byPipeline);
    std::sort(s.waterOrder.begin(), s.waterOrder.end(), byPipeline);
}

// Bins every queued mesh; after a release, every mesh, with the bins' capacities counted again from
// every instance.
void binQueued()
{
    State& s = state();
    if (s.rebuildBins)
    {
        s.rebuildBins = false;
        for (Bin& b : s.bins)
            b.capacity = 0;
        for (Instance& inst : s.instances)
            inst.binned = false;
        for (Stream& st : s.streams)
        {
            st.binned = false;
            st.counted.clear();
        }
        for (uint32_t m = 0; m < s.meshes.size(); ++m)
            if (isAlive(s.meshes[m].generation))
                queueBin(s.meshes[m], m);
        for (uint32_t i = 0; i < s.instances.size(); ++i)
            if (isAlive(s.instances[i].generation))
                refresh(i);
        s.binsChanged = true;
    }
    if (s.rebin.empty())
        return;
    std::vector<uint32_t> queued;
    queued.swap(s.rebin);
    for (uint32_t index : queued)
    {
        Mesh& m = s.meshes[index];
        m.binQueued = false;
        if (!isAlive(m.generation))
            continue;
        if (!binParts(m, index))
            queueBin(m, index);  // a pipeline that is not made yet: again next frame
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
        s.overlay.push_back(Item{pipeline, address, m.geometries[part.geometry], index, m.firstPart + p, blended ? distance : -1.0f,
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
    unsettle(index);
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

// A slot of the mesh table, its row of the mesh records included: a free one, or a new one. The slot
// stays dead (an even generation) until a mesh takes it; a mesh's extra geometries hold slots so.
uint32_t takeMeshSlot()
{
    State& s = state();
    if (!s.freeMeshes.empty())
    {
        const uint32_t index = s.freeMeshes.back();
        s.freeMeshes.pop_back();
        return index;
    }
    const uint32_t index = static_cast<uint32_t>(s.meshes.size());
    s.meshes.emplace_back();
    s.meshRecords.resize(index + 1);
    return index;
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
    if (desc.extraGeometryCount && !desc.extraGeometries)
    {
        logf("mesh %s not added: %u geometries without their records", name, desc.extraGeometryCount);
        return MeshId();
    }
    for (uint32_t g = 0; g < desc.extraGeometryCount; ++g)
        if (!desc.extraGeometries[g] || !desc.extraGeometries[g]->vertices || !desc.extraGeometries[g]->indices)
        {
            logf("mesh %s not added: its geometry %u has no vertices or indices", name, g + 1);
            return MeshId();
        }
    for (uint32_t p = 0; p < desc.partCount; ++p)
        if (desc.parts[p].geometry > desc.extraGeometryCount)
        {
            logf("mesh %s not added: part %u draws geometry %u of %u", name, p, desc.parts[p].geometry,
                 desc.extraGeometryCount + 1);
            return MeshId();
        }

    const uint32_t index = takeMeshSlot();
    std::vector<uint32_t> geometryRows(1, index);
    for (uint32_t g = 0; g < desc.extraGeometryCount; ++g)
        geometryRows.push_back(takeMeshSlot());
    Mesh& m = s.meshes[index];
    m.generation += 1;  // odd: alive
    m.geometry = desc.geometry;
    m.geometries.assign(1, desc.geometry);
    if (desc.extraGeometryCount)
        m.geometries.insert(m.geometries.end(), desc.extraGeometries, desc.extraGeometries + desc.extraGeometryCount);
    m.geometryRows.swap(geometryRows);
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
    m.variantBins.assign(desc.variantCount, {});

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
        r.mesh = m.geometryRows[part.geometry];
        const uint32_t address = material::address(part.material);
        r.material = address == ~0u ? 0u : address;
        r.firstIndex = part.firstIndex;
        r.indexCount = part.indexCount;
        r.vertexOffset = part.vertexOffset;
        r.bin = kNoBin;
        r.blendedModel = kNoBlended;
        s.partRecords.mark(m.firstPart + p);
    }
    for (size_t g = 0; g < m.geometries.size(); ++g)
    {
        // Every row names the mesh's first variant; the culling pass reads it from the mesh's own.
        const uint32_t row = m.geometryRows[g];
        s.meshRecords.rows[row] = meshRecord(*m.geometries[g]);
        s.meshRecords.rows[row].firstVariant = m.firstVariant;
        s.meshRecords.rows[row].indexBase = static_cast<uint32_t>(m.geometries[g]->indices.offset / sizeof(uint16_t));
        s.meshRecords.rows[row].indexBuffer = m.geometries[g]->indices.descriptor;
        s.meshRecords.mark(row);
    }
    ++s.liveMeshes;
    queueBin(m, index);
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
    while (!m->streams.empty())
        dropStream(m->streams.back());
    giveRun(s.freeParts, m->firstPart, m->partCount);
    giveRun(s.freeVariants, m->firstVariant, static_cast<uint32_t>(m->variants.size()));
    giveRun(s.freeLevels, m->firstLevel, static_cast<uint32_t>(m->levels.size()));
    m->generation += 1;
    m->geometry = nullptr;
    for (size_t g = 1; g < m->geometryRows.size(); ++g)
        s.freeMeshes.push_back(m->geometryRows[g]);
    std::vector<const mesh::Geometry*>().swap(m->geometries);
    std::vector<uint32_t>().swap(m->geometryRows);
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
    queueBin(*m, id.index);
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
    if (dry(InstanceId(), "added"))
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
    inst.hidden = desc.hidden;
    inst.shown = false;
    inst.binned = false;
    inst.overlaySlot = kNoSlot;
    inst.movedFrame = 0;
    inst.settled = false;
    inst.cachedCaster = false;
    inst.moverSlot = kNoSlot;

    InstanceRecord& r = s.instanceRecords.rows[index];
    r = InstanceRecord{};
    writeColumns(r.transform, desc.transform);
    std::memcpy(r.previous, r.transform, sizeof(r.previous));
    r.mesh = desc.mesh.index;
    r.variant = desc.variant;
    r.opacity = desc.opacity;
    r.sunVisibility = desc.visibility.sun;
    r.skyVisibility = desc.visibility.sky;
    std::memcpy(r.tint, desc.tint, sizeof(r.tint));
    writeBaked(r, desc.baked);
    r.cull[0] = desc.cull.radius;
    r.cull[1] = desc.cull.size;
    r.cull[2] = desc.cull.keepDistance;
    r.cull[3] = desc.cull.fadeBand;
    r.flags = (desc.castsShadow ? kFlagCastsShadow : 0u) | (desc.worldDecals ? kFlagWorldDecals : 0u) |
              (desc.cull.byPixels ? kFlagByPixels : 0u);
    s.instanceRecords.mark(index);
    ++s.liveInstances;
    unsettle(index);
    refresh(index);
    return InstanceId{index, inst.generation};
}

void removeInstance(InstanceId id)
{
    if (instanceOf(id))
        dropInstance(id.index);
}

StreamId addStream(const StreamDesc& desc)
{
    State& s = state();
    const char* const name = desc.name ? desc.name : "(unnamed)";
    const char* why = !desc.variantCount || !desc.variants ? "no variants"
                      : !desc.capacity                     ? "no capacity"
                      : !desc.writer                       ? "no writer"
                                                           : nullptr;
    for (uint32_t i = 0; !why && i < desc.variantCount; ++i)
    {
        const Mesh* const m = meshOf(desc.variants[i].mesh);
        why = !m ? "a stale mesh" : desc.variants[i].variant >= m->variants.size() ? "a variant the mesh does not have"
                                                                                    : nullptr;
    }
    if (why)
    {
        logf("stream %s not added: %s", name, why);
        return StreamId();
    }
    uint32_t index;
    if (!s.freeStreams.empty())
    {
        index = s.freeStreams.back();
        s.freeStreams.pop_back();
    }
    else
    {
        index = static_cast<uint32_t>(s.streams.size());
        s.streams.emplace_back();
    }
    // A run of free rows (since M5.6: one a removed stream left, as at each level load, rather than
    // growing the table), or else one at the end of the instance table. Its slots in State::instances
    // stay free (never alive) and out of the free list while the stream holds them, and the culling
    // pass of the registered rows skips the rows the writer marks kFlagStream.
    uint32_t first = static_cast<uint32_t>(s.instances.size());
    {
        std::vector<uint32_t> free = s.freeInstances;
        std::sort(free.begin(), free.end());
        for (size_t i = 0; i + desc.capacity <= free.size();)
        {
            if (free[i + desc.capacity - 1] - free[i] == desc.capacity - 1)
            {
                first = free[i];
                break;
            }
            // Skip to the first gap after i.
            size_t j = i + 1;
            while (j < free.size() && free[j] == free[j - 1] + 1)
                ++j;
            i = j;
        }
    }
    if (first == s.instances.size())
    {
        s.instances.resize(first + desc.capacity);
        s.instanceRecords.resize(first + desc.capacity);
    }
    else
        s.freeInstances.erase(std::remove_if(s.freeInstances.begin(), s.freeInstances.end(),
                                             [first, &desc](uint32_t r) { return r >= first && r < first + desc.capacity; }),
                              s.freeInstances.end());
    Stream& st = s.streams[index];
    st.generation += 1;
    st.variants.clear();
    st.meshes.clear();
    st.counted.clear();
    for (uint32_t i = 0; i < desc.variantCount; ++i)
    {
        const uint32_t mi = desc.variants[i].mesh.index;
        st.variants.emplace_back(mi, desc.variants[i].variant);
        if (std::find(st.meshes.begin(), st.meshes.end(), mi) == st.meshes.end())
            st.meshes.push_back(mi);
    }
    st.firstRow = first;
    st.capacity = desc.capacity;
    st.writer = desc.writer;
    st.user = desc.user;
    st.binned = false;
    st.name = name;
    for (uint32_t mi : st.meshes)
    {
        s.meshes[mi].streams.push_back(index);
        queueBin(s.meshes[mi], mi);  // counts the stream's capacity in the bins
    }
    s.streamRows += desc.capacity;
    ++s.liveStreams;
    logf("stream %s: %u rows from %u, %u variants of %zu meshes", name, desc.capacity, first, desc.variantCount,
         st.meshes.size());
    return StreamId{index, st.generation};
}

void removeStream(StreamId id)
{
    State& s = state();
    if (id && id.index < s.streams.size() && s.streams[id.index].generation == id.generation)
        dropStream(id.index);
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
    if (std::memcmp(columns, r.transform, sizeof(columns)) == 0 || dry(id, "transform"))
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
    if (!inst || inst->variant == variant || variant >= s.meshes[inst->mesh].variants.size() || dry(id, "variant"))
        return;
    if (inst->binned)
    {
        countBins(s.meshes[inst->mesh], inst->variant, -1);
        countBins(s.meshes[inst->mesh], variant, 1);
    }
    // A cached caster's old shape leaves the caches, and its new one waits until it settles (M6.7).
    unsettle(id.index);
    inst->variant = variant;
    s.instanceRecords.rows[id.index].variant = variant;
    s.instanceRecords.mark(id.index);
}

void setOpacity(InstanceId id, float opacity)
{
    State& s = state();
    Instance* const inst = instanceOf(id);
    if (!inst || inst->opacity == opacity || dry(id, "opacity"))
        return;
    inst->opacity = opacity;
    s.instanceRecords.rows[id.index].opacity = opacity;
    s.instanceRecords.mark(id.index);
    refresh(id.index);
}

void setBaked(InstanceId id, const Baked& baked)
{
    State& s = state();
    Instance* const inst = instanceOf(id);
    if (!inst || sameBaked(inst->baked, baked) || dry(id, "baked"))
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
    if ((std::memcmp(lo, r.boundsMin, sizeof(lo)) == 0 && std::memcmp(hi, r.boundsMax, sizeof(hi)) == 0)
        || dry(id, "bounds"))
        return;
    std::memcpy(r.boundsMin, lo, sizeof(lo));
    std::memcpy(r.boundsMax, hi, sizeof(hi));
    s.instanceRecords.mark(id.index);
}

void setLayer(InstanceId id, Layer layer)
{
    Instance* const inst = instanceOf(id);
    if (!inst || inst->layer == layer || dry(id, "layer"))
        return;
    inst->layer = layer;
    refresh(id.index);
}

void setCull(InstanceId id, const Cull& cull)
{
    State& s = state();
    if (!instanceOf(id))
        return;
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    const float values[4] = {cull.radius, cull.size, cull.keepDistance, cull.fadeBand};
    const uint32_t flags = cull.byPixels ? r.flags | kFlagByPixels : r.flags & ~kFlagByPixels;
    if ((std::memcmp(values, r.cull, sizeof(values)) == 0 && flags == r.flags) || dry(id, "cull"))
        return;
    std::memcpy(r.cull, values, sizeof(values));
    r.flags = flags;
    s.instanceRecords.mark(id.index);
}

void setMinPixels(float pixels)
{
    if (pixels > 0.0f)
        state().minPixels = pixels;
}

float minPixels()
{
    return state().minPixels;
}

void setHidden(InstanceId id, bool hidden)
{
    Instance* const inst = instanceOf(id);
    if (!inst || inst->hidden == hidden || dry(id, hidden ? "hidden" : "shown"))
        return;
    inst->hidden = hidden;
    refresh(id.index);
}

void setCastsShadow(InstanceId id, bool castsShadow)
{
    State& s = state();
    if (!instanceOf(id))
        return;
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    const uint32_t flags = castsShadow ? r.flags | kFlagCastsShadow : r.flags & ~kFlagCastsShadow;
    if (flags == r.flags || dry(id, "casts shadow"))
        return;
    r.flags = flags;
    s.instanceRecords.mark(id.index);
    noteCaster(id.index);
}

void setWorldDecals(InstanceId id, bool worldDecals)
{
    State& s = state();
    if (!instanceOf(id))
        return;
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    const uint32_t flags = worldDecals ? r.flags | kFlagWorldDecals : r.flags & ~kFlagWorldDecals;
    if (flags == r.flags || dry(id, "world decals"))
        return;
    r.flags = flags;
    s.instanceRecords.mark(id.index);
}

void setVisibility(InstanceId id, const Visibility& visibility)
{
    State& s = state();
    if (!instanceOf(id))
        return;
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    if ((r.sunVisibility == visibility.sun && r.skyVisibility == visibility.sky) || dry(id, "visibility"))
        return;
    r.sunVisibility = visibility.sun;
    r.skyVisibility = visibility.sky;
    s.instanceRecords.mark(id.index);
}

void setTint(InstanceId id, const float* tint)
{
    State& s = state();
    if (!instanceOf(id) || !tint)
        return;
    InstanceRecord& r = s.instanceRecords.rows[id.index];
    if (std::memcmp(r.tint, tint, sizeof(r.tint)) == 0 || dry(id, "tint"))
        return;
    std::memcpy(r.tint, tint, sizeof(r.tint));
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
        if (dry(id, "joints"))
            return;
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
        if (dry(id, "joints"))
            return;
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
        if (dry(id, "texture transforms"))
            return;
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
        if (dry(id, "texture transforms"))
            return;
        std::memcpy(&s.dataRows.rows[row], rows, sizeof(rows));
        s.dataRows.mark(row);
        s.dataRows.mark(row + 1);
    }
}

void beginDryRun(DryRunReport report, void* user)
{
    g_dryRun = report;
    g_dryRunUser = user;
}

void endDryRun()
{
    g_dryRun = nullptr;
    g_dryRunUser = nullptr;
}

uint64_t changeCount()
{
    return g_changes;
}

void setDepthViews(const DepthView* views, uint32_t count)
{
    State& s = state();
    if (count > kMaxDepthViews)
    {
        static bool logged = false;
        if (!logged)
            logf("%u depth views asked for, %u drawn (logged once)", count, kMaxDepthViews);
        logged = true;
        count = kMaxDepthViews;
    }
    s.depthViews.assign(views, views + (views ? count : 0));
}

void takeCasterChanges(std::vector<Sphere>& out)
{
    State& s = state();
    out.insert(out.end(), s.casterChanges.begin(), s.casterChanges.end());
    s.casterChanges.clear();
}

void movingCasters(std::vector<Sphere>& out)
{
    State& s = state();
    for (uint32_t index : s.movers)
        if (isCaster(index))
            out.push_back(sphereOf(index));
}

bool layer(InstanceId id, Layer& out)
{
    const Instance* const inst = instanceOf(id);
    if (!inst)
        return false;
    out = inst->layer;
    return true;
}

bool shown(InstanceId id)
{
    const Instance* const inst = instanceOf(id);
    return inst && !inst->hidden;
}

bool sphere(InstanceId id, Sphere& out)
{
    if (!instanceOf(id))
        return false;
    out = sphereOf(id.index);
    return true;
}

void setLocalViews(const LocalLight* lights, uint32_t lightCount, const LocalFace* faces, uint32_t faceCount)
{
    State& s = state();
    s.localLights.assign(lights, lights + (lights ? lightCount : 0));
    s.localFaces.assign(faces, faces + (faces ? faceCount : 0));
}

uint32_t localDropped()
{
    return state().local.dropped;
}

void beginFrame()
{
    State& s = state();
    ++s.frame;
    s.built = false;
    s.depthViews.clear();
    s.localLights.clear();
    s.localFaces.clear();
    s.local.culled = false;
    s.now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    for (ViewOutput& v : s.views)
        v.culled = v.blendedReady = false;
    s.overlayQuads.blendedReady = false;
    s.movedLast.swap(s.moved);
    s.moved.clear();
    s.overlay.clear();
    s.changedTransforms = 0;
    s.changedJoints = 0;
    s.uploadedBytes = 0;
    s.transparentDraws = 0;
    s.overlayDraws = 0;
    s.indirectDraws = 0;
    s.prepassBins = 0;
    s.binDraws = 0;
}

namespace {

// Makes the view's blended list buffers and the sort's pipelines once; false when one cannot be
// made (logged by the graphics layer).
bool makeBlended(gfx::Device& device, ViewOutput& v)
{
    State& s = state();
    auto buffer = [&device](gfx::Buffer& b, uint64_t size, gfx::BufferUsage usage, const char* name) {
        if (b)
            return true;
        gfx::BufferDesc bd;
        bd.size = size;
        bd.usage = usage;
        bd.memory = gfx::Memory::gpu;
        bd.name = name;
        b = device.createBuffer(bd);
        return bool(b);
    };
    auto pipeline = [&device](gfx::Pipeline& p, const char* entry, const char* name) {
        if (p)
            return true;
        gfx::ComputePipelineDesc cd;
        cd.module = "sort";
        cd.entry = entry;
        cd.name = name;
        p = device.createComputePipeline(cd);
        return bool(p);
    };
    const uint64_t words = uint64_t(kBlendedCapacity) * 4;
    return buffer(v.blendedRecords, uint64_t(kBlendedCapacity) * sizeof(DrawRecord), gfx::BufferUsage::storage,
                  "gpuscene blended records") &&
           buffer(v.blendedKeys[0], words, gfx::BufferUsage::storage, "gpuscene blended keys") &&
           buffer(v.blendedKeys[1], words, gfx::BufferUsage::storage, "gpuscene blended keys (sort)") &&
           buffer(v.blendedValues[0], words, gfx::BufferUsage::storage, "gpuscene blended values") &&
           buffer(v.blendedValues[1], words, gfx::BufferUsage::storage, "gpuscene blended values (sort)") &&
           buffer(v.sortHistogram, uint64_t(kSortTiles) * 256 * 4, gfx::BufferUsage::storage, "gpuscene sort histogram") &&
           buffer(v.blendedArgs, uint64_t(kBlendedCapacity) * sizeof(gfx::DrawArgs),
                  gfx::BufferUsage::storage | gfx::BufferUsage::indirect, "gpuscene blended draws") &&
           pipeline(s.sortCount, "csCount", "gpuscene sort count") &&
           pipeline(s.sortScan, "csScan", "gpuscene sort scan") &&
           pipeline(s.sortScatter, "csScatter", "gpuscene sort scatter") &&
           pipeline(s.sortEmit, "csEmit", "gpuscene sort emit");
}

// Sorts the view's blended list back to front (four radix passes over its keys, the result back in
// the first pair of buffers) and writes its draws in that order.
void sortBlended(gfx::CommandList& cmd, ViewOutput& v)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    SortPush push{};
    push.histogram = device->descriptor(v.sortHistogram);
    push.countBuffer = device->descriptor(v.counts.buffer);
    push.countOffset = static_cast<uint32_t>(v.statsOffset + kBlendedCountOffset);
    push.tiles = kSortTiles;
    push.records = device->descriptor(v.blendedRecords);
    push.parts = device->descriptor(s.partRecords.buffer);
    push.args = device->descriptor(v.blendedArgs);
    for (uint32_t pass = 0; pass < 4; ++pass)
    {
        const uint32_t from = pass & 1, to = from ^ 1;
        push.keysIn = device->descriptor(v.blendedKeys[from]);
        push.valuesIn = device->descriptor(v.blendedValues[from]);
        push.keysOut = device->descriptor(v.blendedKeys[to]);
        push.valuesOut = device->descriptor(v.blendedValues[to]);
        push.shift = pass * 8;
        cmd.dispatch(s.sortCount, &push, sizeof(push), kSortTiles, 1, 1, "sort count");
        cmd.dispatch(s.sortScan, &push, sizeof(push), 1, 1, 1, "sort scan");
        cmd.dispatch(s.sortScatter, &push, sizeof(push), kSortTiles, 1, 1, "sort scatter");
    }
    push.valuesIn = device->descriptor(v.blendedValues[0]);
    cmd.dispatch(s.sortEmit, &push, sizeof(push), kBlendedCapacity / 64, 1, 1, "sort emit");
    v.blendedReady = true;
}

// Runs the culling pass for one view into its outputs, then, for the camera, sorts its blended list.
// The scene's tables are uploaded and its bins laid out before. `camera` is the scene's camera, from
// which the range, the fade and the levels are measured; `depth` is null for the camera's own view,
// else the depth view (M6.5) whose frustum the pass culls against.
void cullView(gfx::CommandList& cmd, ViewOutput& v, const scene::View& camera, const DepthView* depth)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const scene::View& view = depth ? depth->view : camera;
    const Projection proj = projection(camera);

    // The statistics of the frame that last used this readback buffer, which the GPU has finished.
    const uint32_t ring = static_cast<uint32_t>(s.frame % kStatsRing);
    if (v.statsFrame[ring])
    {
        if (const void* mapped = device->mapped(v.statsReadback[ring]))
        {
            std::memcpy(&v.gpu, mapped, sizeof(v.gpu));
            v.visibility.resize(v.statsWords[ring]);
            if (v.statsWords[ring])
                std::memcpy(v.visibility.data(), static_cast<const char*>(mapped) + sizeof(GpuStats),
                            size_t(v.statsWords[ring]) * 4);
            v.visibilityFrame = v.statsFrame[ring];
        }
        v.statsFrame[ring] = 0;
    }

    const uint32_t binCount = static_cast<uint32_t>(s.bins.size());
    v.statsOffset = (uint64_t(binCount) * 4 + 15) & ~uint64_t(15);
    // The visibility bits after the statistics, a word per 32 rows of the instance table.
    v.visibilityWords = depth ? 0u : static_cast<uint32_t>((s.instanceRecords.rows.size() + 31) / 32);
    const uint64_t statsBytes = sizeof(GpuStats) + uint64_t(v.visibilityWords) * 4;
    if ((!depth && !makeBlended(*device, v)) || !s.cullPipeline || !s.meshRecords.buffer || !s.partRecords.buffer ||
        !s.instanceRecords.buffer || !s.variantRecords.buffer || !s.binRecords.buffer ||
        !v.commands.reserve(*device, std::max<uint64_t>(s.binSpace, 1) * sizeof(gfx::DrawIndexedArgs)) ||
        !v.drawRecords.reserve(*device, std::max<uint64_t>(s.binSpace, 1) * sizeof(DrawRecord)) ||
        !v.counts.reserve(*device, v.statsOffset + statsBytes))
    {
        v.gpu = GpuStats{};
        return;
    }
    if (!v.statsReadback[ring] || v.statsReadbackSize[ring] < statsBytes)
    {
        device->destroy(v.statsReadback[ring]);
        gfx::BufferDesc bd;
        bd.size = std::max<uint64_t>(statsBytes, sizeof(GpuStats) + 4096);
        while (bd.size < statsBytes)
            bd.size *= 2;
        bd.memory = gfx::Memory::readback;
        bd.name = "gpuscene statistics";
        v.statsReadback[ring] = device->createBuffer(bd);
        v.statsReadbackSize[ring] = v.statsReadback[ring] ? bd.size : 0;
    }
    const gfx::TransientAllocation constantBlock = device->transient(sizeof(CullConstants), 16);
    if (!constantBlock)
        return;  // logged by the graphics layer
    CullConstants constants{};
    scene::viewPlanes(view, constants.planes);
    constants.camera[0] = camera.position[0];
    constants.camera[1] = camera.position[1];
    constants.camera[2] = camera.position[2];
    constants.camera[3] = proj.nearPlane;
    constants.lod[0] = proj.scale;
    constants.lod[1] = proj.perspective ? 1.0f : 0.0f;
    // BF2_REND_VK_LEVEL_PIXELS replaces the threshold, a debug view (M5.12): a large one draws every
    // chain's coarse levels near the camera, to compare them with the full detail.
    static const float levelPixels = [] {
        const char* env = std::getenv("BF2_REND_VK_LEVEL_PIXELS");
        const float v = env ? float(std::atof(env)) : 0.0f;
        return v > 0.0f ? v : kLevelPixels;
    }();
    constants.lod[2] = levelPixels * (depth && depth->levelScale > 0.0f ? depth->levelScale : 1.0f);
    constants.lod[3] = kCrossfadeBand;
    constants.view[0] = camera.zoom > 0.0f ? camera.zoom : 1.0f;
    // [TEMP] BF2_REND_VK_CULL_IGNORE_ZOOM=1 culls as if unmagnified, to check that a zoomed view
    // draws further (tools/rendvk/scene-views.txt). [RETIRE-WHEN: m5-close] M5.14 drops it.
    static const bool ignoreZoom = [] {
        const char* env = std::getenv("BF2_REND_VK_CULL_IGNORE_ZOOM");
        return env && env[0] == '1';
    }();
    if (ignoreZoom)
        constants.view[0] = 1.0f;
    constants.view[1] = camera.range;
    constants.view[2] = s.minPixels;
    if (depth)
    {
        constants.depth[0] = 1.0f;
        constants.depth[1] = depth->sizeScale > 0.0f ? depth->sizeScale : 1.0f;
        constants.depth[2] = depth->castersOnly ? 1.0f : 0.0f;
    }
    std::memcpy(constantBlock.data, &constants, sizeof(constants));

    CullPush push{};
    push.constantsBuffer = device->descriptor(constantBlock.buffer);
    push.constantsOffset = static_cast<uint32_t>(constantBlock.offset);
    push.instanceCount = static_cast<uint32_t>(s.instanceRecords.rows.size());
    push.binBuffer = device->descriptor(s.binRecords.buffer);
    push.meshBuffer = device->descriptor(s.meshRecords.buffer);
    push.partBuffer = device->descriptor(s.partRecords.buffer);
    push.instanceBuffer = device->descriptor(s.instanceRecords.buffer);
    push.variantBuffer = device->descriptor(s.variantRecords.buffer);
    push.levelBuffer = s.levelRecords.buffer ? device->descriptor(s.levelRecords.buffer) : 0u;
    push.commandBuffer = device->descriptor(v.commands.buffer);
    push.drawBuffer = device->descriptor(v.drawRecords.buffer);
    push.countBuffer = device->descriptor(v.counts.buffer);
    push.statsOffset = static_cast<uint32_t>(v.statsOffset);
    // A depth view has no blended list and no visibility bits.
    push.blendedRecords = depth ? 0u : device->descriptor(v.blendedRecords);
    push.blendedKeys = depth ? 0u : device->descriptor(v.blendedKeys[0]);
    push.blendedValues = depth ? 0u : device->descriptor(v.blendedValues[0]);
    push.blendedCapacity = depth ? 0u : kBlendedCapacity;
    push.visibilityOffset = depth ? 0u : static_cast<uint32_t>(v.statsOffset + sizeof(GpuStats));
    if (!depth)
        push.lights = scene::lightReach();
    const char* const cullName = depth ? "cull depth view" : "cull";
    const char* const streamName = depth ? "cull depth view stream" : "cull stream";

    cmd.fill(v.counts.buffer, 0, v.statsOffset + statsBytes, 0);
    cmd.dispatch(s.cullPipeline, &push, sizeof(push), (push.instanceCount + 63) / 64, 1, 1, cullName);
    // Each stream's rows, as many as its count says.
    if (s.liveStreams && s.streamCounts)
        for (uint32_t i = 0; i < s.streams.size(); ++i)
        {
            const Stream& st = s.streams[i];
            if (!isAlive(st.generation))
                continue;
            push.firstRow = st.firstRow;
            push.instanceCount = st.capacity;
            push.streamCounts = device->descriptor(s.streamCounts);
            push.streamCountOffset = i * 4;
            push.visibilityOffset = 0;
            cmd.dispatch(s.cullPipeline, &push, sizeof(push), (st.capacity + 63) / 64, 1, 1, streamName);
        }
    // The quads keyed into the same list (M5.9).
    if (s.quadWriter && !depth)
    {
        QuadTarget t;
        t.list = QuadList::world;
        t.records = push.blendedRecords;
        t.keys = push.blendedKeys;
        t.values = push.blendedValues;
        t.countBuffer = push.countBuffer;
        t.countOffset = static_cast<uint32_t>(v.statsOffset + kBlendedCountOffset);
        t.capacity = kBlendedCapacity;
        t.view = &view;
        s.quadWriter(cmd, t, s.quadUser);
    }
    v.culled = true;
    if (&v == &s.views[0])
        s.waterReady = true;
    if (!depth)
        sortBlended(cmd, v);
    if (v.statsReadback[ring] && cmd.copy(v.counts.buffer, v.statsOffset, v.statsReadback[ring], 0, statsBytes))
    {
        v.statsFrame[ring] = s.frame;
        v.statsWords[ring] = v.visibilityWords;
    }
}

// Zeroes the streams' counts and runs their writers (GpuScene.h, StreamTarget). Streams are skipped
// for the frame when the instance table or the count buffer cannot be had.
void writeStreams(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.liveStreams || !s.instanceRecords.buffer)
        return;
    const uint32_t needed = static_cast<uint32_t>(s.streams.size());
    if (!s.streamCounts || s.streamCountsCapacity < needed)
    {
        uint32_t grown = s.streamCountsCapacity ? s.streamCountsCapacity : 16;
        while (grown < needed)
            grown *= 2;
        gfx::BufferDesc bd;
        bd.size = uint64_t(grown) * 4;
        bd.usage = gfx::BufferUsage::storage;
        bd.memory = gfx::Memory::gpu;
        bd.name = "gpuscene stream counts";
        const gfx::Buffer made = device->createBuffer(bd);
        if (!made)
            return;  // logged by the graphics layer
        device->destroy(s.streamCounts);
        s.streamCounts = made;
        s.streamCountsCapacity = grown;
    }
    cmd.fill(s.streamCounts, 0, uint64_t(s.streamCountsCapacity) * 4, 0);
    for (uint32_t i = 0; i < s.streams.size(); ++i)
    {
        const Stream& st = s.streams[i];
        if (!isAlive(st.generation))
            continue;
        StreamTarget t;
        t.instanceBuffer = device->descriptor(s.instanceRecords.buffer);
        t.firstRow = st.firstRow;
        t.capacity = st.capacity;
        t.countBuffer = device->descriptor(s.streamCounts);
        t.countOffset = i * 4;
        t.frame = s.frame;
        st.writer(cmd, t, st.user);
    }
}

// The overlay's blended list (M5.9): the quad writer's overlay quads alone, sorted back to front from
// the camera `view`. Not drawn this frame when a buffer cannot be had.
void sortOverlayQuads(gfx::CommandList& cmd, const scene::View& view)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    ViewOutput& v = s.overlayQuads;
    if (!s.quadWriter || !makeBlended(*device, v) || !v.counts.reserve(*device, sizeof(GpuStats)))
        return;
    v.statsOffset = 0;
    cmd.fill(v.counts.buffer, 0, sizeof(GpuStats), 0);
    QuadTarget t;
    t.list = QuadList::overlay;
    t.records = device->descriptor(v.blendedRecords);
    t.keys = device->descriptor(v.blendedKeys[0]);
    t.values = device->descriptor(v.blendedValues[0]);
    t.countBuffer = device->descriptor(v.counts.buffer);
    t.countOffset = kBlendedCountOffset;
    t.capacity = kBlendedCapacity;
    t.view = &view;
    s.quadWriter(cmd, t, s.quadUser);
    sortBlended(cmd, v);
}

// The culling pass over the camera's view and the frame's depth views (M6.5), each into its own
// outputs (State::views: the camera's first).
void cullViews(gfx::CommandList& cmd, const scene::View& camera)
{
    State& s = state();
    const size_t count = 1 + s.depthViews.size();
    if (s.views.size() < count)
        s.views.resize(count);
    cullView(cmd, s.views[0], camera, nullptr);
    for (size_t i = 0; i < s.depthViews.size(); ++i)
        cullView(cmd, s.views[1 + i], camera, &s.depthViews[i]);
}

// The local views' culling pass (M6.7): one dispatch over the registered rows for every light and
// face of the frame (setLocalViews), into the local outputs. Skipped for the frame when a buffer
// cannot be had.
void cullLocal(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    LocalOutput& o = s.local;
    // The dropped count of the frame that last used this readback buffer.
    const uint32_t ring = static_cast<uint32_t>(s.frame % kStatsRing);
    if (o.readbackFrame[ring])
    {
        if (const void* mapped = device->mapped(o.readback[ring]))
            std::memcpy(&o.dropped, mapped, sizeof(o.dropped));
        o.readbackFrame[ring] = 0;
    }
    if (s.localLights.empty() || s.localFaces.empty())
        return;
    if (!s.localPipeline)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "cull";
        cd.entry = "csLocal";
        cd.name = "gpuscene local cull";
        s.localPipeline = device->createComputePipeline(cd);
    }
    const uint32_t binCount = static_cast<uint32_t>(s.bins.size());
    const uint32_t space = std::max<uint32_t>(s.binSpace, 1) * kLocalSpace;
    o.binCount = binCount;
    o.space = space;
    o.droppedOffset = (uint64_t(binCount) * kLocalTargets * 4 + 15) & ~uint64_t(15);
    if (!s.localPipeline || !s.meshRecords.buffer || !s.partRecords.buffer || !s.instanceRecords.buffer ||
        !s.variantRecords.buffer || !s.binRecords.buffer ||
        !o.commands.reserve(*device, uint64_t(space) * kLocalTargets * sizeof(gfx::DrawIndexedArgs)) ||
        !o.drawRecords.reserve(*device, uint64_t(space) * kLocalTargets * sizeof(DrawRecord)) ||
        !o.counts.reserve(*device, o.droppedOffset + 16))
        return;
    if (!o.readback[ring])
    {
        gfx::BufferDesc bd;
        bd.size = 16;
        bd.memory = gfx::Memory::readback;
        bd.name = "gpuscene local dropped";
        o.readback[ring] = device->createBuffer(bd);
    }

    const uint32_t lightCount = static_cast<uint32_t>(s.localLights.size());
    const uint32_t faceCount = static_cast<uint32_t>(s.localFaces.size());
    const uint64_t facesOffset = uint64_t(lightCount) * sizeof(LocalCullLight);
    const gfx::TransientAllocation block =
        device->transient(facesOffset + uint64_t(faceCount) * sizeof(LocalCullFace), 16);
    if (!block)
        return;  // logged by the graphics layer
    LocalCullLight* const lights = static_cast<LocalCullLight*>(block.data);
    for (uint32_t i = 0; i < lightCount; ++i)
    {
        const LocalLight& l = s.localLights[i];
        LocalCullLight& c = lights[i];
        c = LocalCullLight{};
        c.position[0] = l.position[0];
        c.position[1] = l.position[1];
        c.position[2] = l.position[2];
        c.position[3] = l.range;
        c.params[0] = l.levelScale;
        c.params[1] = 0.05f;
        c.faces[0] = l.firstFace;
        c.faces[1] = std::min(l.faceCount, faceCount > l.firstFace ? faceCount - l.firstFace : 0u);
        for (uint32_t k = 0; k < kLocalExcluded; ++k)
            c.excluded[k] = instanceOf(l.excluded[k]) ? l.excluded[k].index : ~0u;
    }
    LocalCullFace* const faces =
        reinterpret_cast<LocalCullFace*>(static_cast<char*>(block.data) + facesOffset);
    for (uint32_t i = 0; i < faceCount; ++i)
    {
        const LocalFace& f = s.localFaces[i];
        std::memcpy(faces[i].planes, f.planes, sizeof(f.planes));
        faces[i].mode[0] = std::min(f.target, kLocalTargets - 1);
        faces[i].mode[1] = static_cast<uint32_t>(f.mode);
        faces[i].mode[2] = faces[i].mode[3] = 0;
    }

    static const float levelPixels = [] {
        const char* env = std::getenv("BF2_REND_VK_LEVEL_PIXELS");
        const float v = env ? float(std::atof(env)) : 0.0f;
        return v > 0.0f ? v : kLevelPixels;
    }();
    LocalPush push{};
    push.constantsBuffer = device->descriptor(block.buffer);
    push.constantsOffset = static_cast<uint32_t>(block.offset);
    push.lightCount = lightCount;
    push.instanceCount = static_cast<uint32_t>(s.instanceRecords.rows.size());
    push.binBuffer = device->descriptor(s.binRecords.buffer);
    push.meshBuffer = device->descriptor(s.meshRecords.buffer);
    push.partBuffer = device->descriptor(s.partRecords.buffer);
    push.instanceBuffer = device->descriptor(s.instanceRecords.buffer);
    push.variantBuffer = device->descriptor(s.variantRecords.buffer);
    push.levelBuffer = s.levelRecords.buffer ? device->descriptor(s.levelRecords.buffer) : 0u;
    push.commandBuffer = device->descriptor(o.commands.buffer);
    push.drawBuffer = device->descriptor(o.drawRecords.buffer);
    push.countBuffer = device->descriptor(o.counts.buffer);
    push.binCount = binCount;
    push.space = space;
    push.droppedOffset = static_cast<uint32_t>(o.droppedOffset);
    push.facesOffset = static_cast<uint32_t>(block.offset + facesOffset);
    push.levelPixels = levelPixels;
    cmd.fill(o.counts.buffer, 0, o.droppedOffset + 16, 0);
    cmd.dispatch(s.localPipeline, &push, sizeof(push), (push.instanceCount + 63) / 64, 1, 1, "cull local views");
    o.culled = true;
    if (o.readback[ring] && cmd.copy(o.counts.buffer, o.droppedOffset, o.readback[ring], 0, 4))
        o.readbackFrame[ring] = s.frame;
}

} // namespace

void cull(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || s.built)
        return;
    s.built = true;
    settlePrevious();
    settleMovers();
    binQueued();
    layoutBins();

    // The CPU's bucket: the overlay instances.
    const scene::View& view = scene::view();
    for (uint32_t index : s.overlaySet)
    {
        const Instance& inst = s.instances[index];
        addOverlay(s.meshes[inst.mesh], inst, index, s.instanceRecords.rows[index], view);
    }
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
    s.uploadedBytes += s.binRecords.flush(*device);

    if (!s.cullPipeline)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "cull";
        cd.name = "gpuscene cull";
        s.cullPipeline = device->createComputePipeline(cd);
    }
    writeStreams(cmd);
    cullViews(cmd, view);
    cullLocal(cmd);
    sortOverlayQuads(cmd, view);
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
        records[i] = DrawRecord{items[i].instance, items[i].part, items[i].lo, items[i].hi};
    Push push{frame.buffer,
              frame.offset,
              device->descriptor(s.meshRecords.buffer),
              device->descriptor(s.partRecords.buffer),
              device->descriptor(s.instanceRecords.buffer),
              device->descriptor(table.buffer),
              static_cast<uint32_t>(table.offset),
              material::buffer(),
              device->descriptor(s.dataRows.buffer),
              0u,
              {0u, 0u}};
    uint32_t pipeline = 0;
    bool own = false;
    const mesh::Geometry* bound = nullptr;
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
        if (item.geometry != bound)
        {
            bound = item.geometry;
            cmd.setIndexBuffer(bound->indices.buffer, bound->indices.offset, gfx::IndexType::uint16);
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
    ViewOutput& v = s.views[0];  // the camera's

    if (bucket == Bucket::opaque)
    {
        if (!v.culled)
            return;
        const Push push{frame.buffer,
                        frame.offset,
                        device->descriptor(s.meshRecords.buffer),
                        device->descriptor(s.partRecords.buffer),
                        device->descriptor(s.instanceRecords.buffer),
                        device->descriptor(v.drawRecords.buffer),
                        0u,
                        material::buffer(),
                        device->descriptor(s.dataRows.buffer),
                        0u,
                        {0u, 0u}};
        // The cut-out bins' depth first, so every bin after it is shaded only where it is seen.
        uint32_t pipeline = 0;
        for (uint32_t b : s.drawOrder)
        {
            const Bin& bin = s.bins[b];
            if (!bin.prepass)
                continue;
            if (bin.prepass.index != pipeline)
            {
                pipeline = bin.prepass.index;
                cmd.setPipeline(bin.prepass);
                cmd.pushConstants(&push, sizeof(push));
            }
            cmd.setIndexBuffer(bin.indices, 0, gfx::IndexType::uint16);
            cmd.drawIndexedIndirect(v.commands.buffer, uint64_t(bin.first) * sizeof(gfx::DrawIndexedArgs),
                                    v.counts.buffer, uint64_t(b) * 4, bin.capacity);
            ++s.prepassBins;
        }
        pipeline = 0;
        for (uint32_t b : s.drawOrder)
        {
            const Bin& bin = s.bins[b];
            if (bin.pipeline.index != pipeline)
            {
                pipeline = bin.pipeline.index;
                cmd.setPipeline(bin.pipeline);
                cmd.pushConstants(&push, sizeof(push));
            }
            cmd.setIndexBuffer(bin.indices, 0, gfx::IndexType::uint16);
            cmd.drawIndexedIndirect(v.commands.buffer, uint64_t(bin.first) * sizeof(gfx::DrawIndexedArgs),
                                    v.counts.buffer, uint64_t(b) * 4, bin.capacity);
            s.binDraws += bin.capacity;
        }
        s.indirectDraws = static_cast<uint32_t>(s.drawOrder.size()) + s.prepassBins;
        v.culled = false;
        return;
    }
    if (bucket == Bucket::water || bucket == Bucket::waterDepth)
    {
        // The water bins (M5.11), from the camera's draws the culling pass wrote this frame.
        if (!s.waterReady || s.waterOrder.empty())
            return;
        const Push push{frame.buffer,
                        frame.offset,
                        device->descriptor(s.meshRecords.buffer),
                        device->descriptor(s.partRecords.buffer),
                        device->descriptor(s.instanceRecords.buffer),
                        device->descriptor(v.drawRecords.buffer),
                        0u,
                        material::buffer(),
                        device->descriptor(s.dataRows.buffer),
                        0u,
                        {0u, 0u}};
        uint32_t pipeline = 0;
        for (uint32_t b : s.waterOrder)
        {
            const Bin& bin = s.bins[b];
            const gfx::Pipeline p = bucket == Bucket::water ? bin.pipeline : bin.prepass;
            if (p.index != pipeline)
            {
                pipeline = p.index;
                cmd.setPipeline(p);
                cmd.pushConstants(&push, sizeof(push));
            }
            cmd.setIndexBuffer(bin.indices, 0, gfx::IndexType::uint16);
            cmd.drawIndexedIndirect(v.commands.buffer, uint64_t(bin.first) * sizeof(gfx::DrawIndexedArgs),
                                    v.counts.buffer, uint64_t(b) * 4, bin.capacity);
            ++s.indirectDraws;
        }
        return;
    }
    if (bucket == Bucket::overlay)
    {
        const scene::FrameRef own = overlayFrame ? *overlayFrame : frame;
        s.overlayDraws += drawItems(cmd, s.overlay, frame, own);
        // The overlay's quads after its parts, with the overlay's view (M5.9).
        ViewOutput& q = s.overlayQuads;
        if (q.blendedReady && s.blendedPipeline)
        {
            q.blendedReady = false;
            const Push push{own.buffer,
                            own.offset,
                            device->descriptor(s.meshRecords.buffer),
                            device->descriptor(s.partRecords.buffer),
                            device->descriptor(s.instanceRecords.buffer),
                            device->descriptor(q.blendedRecords),
                            0u,
                            material::buffer(),
                            device->descriptor(s.dataRows.buffer),
                            device->descriptor(q.blendedValues[0]),
                            {0u, 0u}};
            cmd.setPipeline(s.blendedPipeline);
            cmd.pushConstants(&push, sizeof(push));
            cmd.drawIndirect(q.blendedArgs, 0, q.counts.buffer, kBlendedCountOffset, kBlendedCapacity);
            s.transparentDraws += 1;
        }
        return;
    }
    // The blended list, sorted back to front, in the one blended pipeline.
    if (!v.blendedReady || !s.blendedPipeline)
        return;
    v.blendedReady = false;
    const Push push{frame.buffer,
                    frame.offset,
                    device->descriptor(s.meshRecords.buffer),
                    device->descriptor(s.partRecords.buffer),
                    device->descriptor(s.instanceRecords.buffer),
                    device->descriptor(v.blendedRecords),
                    0u,
                    material::buffer(),
                    device->descriptor(s.dataRows.buffer),
                    device->descriptor(v.blendedValues[0]),
                    {0u, 0u}};
    cmd.setPipeline(s.blendedPipeline);
    cmd.pushConstants(&push, sizeof(push));
    cmd.drawIndirect(v.blendedArgs, 0, v.counts.buffer, v.statsOffset + kBlendedCountOffset, kBlendedCapacity);
    s.transparentDraws += 1;
}

void endFrame()
{
    State& s = state();
    const GpuStats& gpu = s.views[0].gpu;  // the camera's
    s.last.meshes = s.liveMeshes;
    s.last.instances = s.liveInstances;
    s.last.shown = s.shownInstances;
    s.last.changedTransforms = s.changedTransforms;
    s.last.visible = gpu.visible;
    s.last.draws = gpu.draws;
    s.last.levelDraws = gpu.levelDraws;
    s.last.triangles = gpu.triangles;
    s.last.fading = gpu.fading;
    s.last.crossfades = gpu.crossfades;
    s.last.binDraws = s.binDraws;
    s.last.transparentDraws = gpu.blended;
    s.last.blendedDropped = gpu.blendedDropped;
    s.last.overlayDraws = s.overlayDraws;
    s.last.joints = s.changedJoints;
    s.last.bins = s.indirectDraws;
    s.last.prepassBins = s.prepassBins;
    s.last.streams = s.liveStreams;
    s.last.streamRows = s.streamRows;
    s.last.uploadedBytes = s.uploadedBytes;
    // The depth views' (M6.5), summed.
    s.last.depthViews = static_cast<uint32_t>(s.depthViews.size());
    s.last.depthVisible = s.last.depthDraws = 0;
    s.last.depthTriangles = 0;
    for (size_t i = 1; i <= s.depthViews.size() && i < s.views.size(); ++i)
    {
        s.last.depthVisible += s.views[i].gpu.visible;
        s.last.depthDraws += s.views[i].gpu.draws;
        s.last.depthTriangles += s.views[i].gpu.triangles;
    }
    s.overlay.clear();
    s.waterReady = false;
    for (ViewOutput& v : s.views)
        v.culled = v.blendedReady = false;
    s.overlayQuads.blendedReady = false;
    gfx::Device* const device = bridge::device();
    if (device)
    {
        device->addCount("gpuscene instances", s.last.instances);
        device->addCount("gpuscene shown", s.last.shown);
        device->addCount("gpuscene changed transforms", s.last.changedTransforms);
        device->addCount("gpuscene visible", s.last.visible);
        device->addCount("gpuscene draws", s.last.draws);
        device->addCount("gpuscene level draws", s.last.levelDraws);
        device->addCount("gpuscene triangles", s.last.triangles);
        device->addCount("gpuscene fading", s.last.fading);
        device->addCount("gpuscene crossfades", s.last.crossfades);
        device->addCount("gpuscene bin draws", s.last.binDraws);
        device->addCount("gpuscene blended draws", s.last.transparentDraws);
        device->addCount("gpuscene blended dropped", s.last.blendedDropped);
        device->addCount("gpuscene overlay draws", s.last.overlayDraws);
        device->addCount("gpuscene changed joints", s.last.joints);
        device->addCount("gpuscene indirect draws", s.last.bins);
        device->addCount("gpuscene prepass bins", s.last.prepassBins);
        device->addCount("gpuscene stream rows", s.last.streamRows);
        device->addCount("gpuscene uploaded bytes", s.last.uploadedBytes);
        if (s.last.depthViews)
        {
            device->addCount("gpuscene depth views", s.last.depthViews);
            device->addCount("gpuscene depth visible", s.last.depthVisible);
            device->addCount("gpuscene depth draws", s.last.depthDraws);
            device->addCount("gpuscene depth triangles", s.last.depthTriangles);
        }
    }
}

void drawDepth(gfx::CommandList& cmd, uint32_t view, const scene::FrameRef& frame)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || !s.built || view >= s.depthViews.size() || 1 + view >= s.views.size() || !s.meshRecords.buffer ||
        !s.partRecords.buffer || !s.instanceRecords.buffer || !s.dataRows.buffer)
        return;
    ViewOutput& v = s.views[1 + view];
    if (!v.culled)
        return;
    const Push push{frame.buffer,
                    frame.offset,
                    device->descriptor(s.meshRecords.buffer),
                    device->descriptor(s.partRecords.buffer),
                    device->descriptor(s.instanceRecords.buffer),
                    device->descriptor(v.drawRecords.buffer),
                    0u,
                    material::buffer(),
                    device->descriptor(s.dataRows.buffer),
                    0u,
                    {0u, 0u}};
    // Every bin with a depth pipeline, in the camera's pipeline order; the parts of the others wrote
    // no draws in this view (kPartNoDepth).
    uint32_t pipeline = 0;
    for (uint32_t b : s.drawOrder)
    {
        const Bin& bin = s.bins[b];
        if (!bin.depth)
            continue;
        if (bin.depth.index != pipeline)
        {
            pipeline = bin.depth.index;
            cmd.setPipeline(bin.depth);
            cmd.pushConstants(&push, sizeof(push));
        }
        cmd.setIndexBuffer(bin.indices, 0, gfx::IndexType::uint16);
        cmd.drawIndexedIndirect(v.commands.buffer, uint64_t(bin.first) * sizeof(gfx::DrawIndexedArgs),
                                v.counts.buffer, uint64_t(b) * 4, bin.capacity);
    }
}

void drawLocal(gfx::CommandList& cmd, uint32_t target, const scene::FrameRef& frame, uint32_t faces,
               uint32_t facesOffset)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const LocalOutput& o = s.local;
    if (!device || !s.built || !o.culled || target >= kLocalTargets || !s.meshRecords.buffer ||
        !s.partRecords.buffer || !s.instanceRecords.buffer || !s.dataRows.buffer)
        return;
    const Push push{frame.buffer,
                    frame.offset,
                    device->descriptor(s.meshRecords.buffer),
                    device->descriptor(s.partRecords.buffer),
                    device->descriptor(s.instanceRecords.buffer),
                    device->descriptor(o.drawRecords.buffer),
                    0u,
                    material::buffer(),
                    device->descriptor(s.dataRows.buffer),
                    0u,
                    {faces, facesOffset}};
    uint32_t pipeline = 0;
    for (uint32_t b : s.drawOrder)
    {
        const Bin& bin = s.bins[b];
        if (!bin.local || b >= o.binCount)
            continue;
        if (bin.local.index != pipeline)
        {
            pipeline = bin.local.index;
            cmd.setPipeline(bin.local);
            cmd.pushConstants(&push, sizeof(push));
        }
        cmd.setIndexBuffer(bin.indices, 0, gfx::IndexType::uint16);
        const uint64_t first = uint64_t(target) * o.space + uint64_t(bin.first) * kLocalSpace;
        cmd.drawIndexedIndirect(o.commands.buffer, first * sizeof(gfx::DrawIndexedArgs), o.counts.buffer,
                                (uint64_t(target) * o.binCount + b) * 4, bin.space * kLocalSpace);
    }
}

uint32_t drawInstance(gfx::CommandList& cmd, InstanceId id, const char* pass, const scene::FrameRef& frame)
{
    State& s = state();
    const Instance* const inst = instanceOf(id);
    if (!inst || !pass || !bridge::device())
        return 0;
    const Mesh& m = s.meshes[inst->mesh];
    const Variant& v = m.variants[inst->variant];
    std::vector<Item> items;
    for (uint32_t p = v.firstPart; p < v.firstPart + v.partCount; ++p)
    {
        const Part& part = m.parts[p];
        const uint32_t address = material::address(part.material);
        if (!part.indexCount || address == ~0u)
            continue;
        const material::ModelId model = material::model(part.material);
        if (!material::hasEntry(model, pass))
            continue;
        const gfx::Pipeline pipeline = material::pipeline(model, pass, material::state(part.material));
        if (!pipeline)
            continue;
        items.push_back(Item{pipeline, address, m.geometries[part.geometry], id.index, m.firstPart + p, -1.0f});
    }
    return drawItems(cmd, items, frame, frame);
}

bool drawsWater()
{
    return !state().waterOrder.empty();
}

void logCounts(const char* when)
{
    const State& s = state();
    logf("%s: %u meshes, %u instances", when, s.liveMeshes, s.liveInstances);
}

void addBlendedModel(material::ModelId model, const char* module)
{
    State& s = state();
    static const char* const kModules[] = {BF2_REND_VK_BLENDED_MODELS};
    for (uint32_t i = 0; i < sizeof(kModules) / sizeof(kModules[0]); ++i)
        if (module && std::strcmp(kModules[i], module) == 0)
        {
            s.blendedModels[model] = i;
            for (uint32_t m = 0; m < s.meshes.size(); ++m)
                if (isAlive(s.meshes[m].generation))
                    queueBin(s.meshes[m], m);
            return;
        }
    logf("blended function %s is not one the build lists (BF2_REND_VK_BLENDED_MODELS); not added",
         module ? module : "(null)");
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

        // The one blended pipeline (blended.slang): premultiplied alpha over what is drawn, depth
        // tested and not written, both faces (one-sided materials discard their back faces).
        gfx::PipelineDesc pd;
        pd.name = "gpuscene blended";
        pd.module = "blended";
        pd.topology = gfx::Topology::triangleList;
        pd.cull = gfx::CullMode::none;
        pd.frontFace = gfx::FrontFace::clockwise;
        // Since M6.4 it writes its coverage into the scene's mask too, keeping the largest.
        scene::describeTargets(pd, scene::kWritesMask);
        gfx::BlendState& b = pd.blend[0];
        b.enable = true;
        b.srcColour = b.srcAlpha = gfx::BlendFactor::one;
        b.dstColour = b.dstAlpha = gfx::BlendFactor::invSrcAlpha;
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = true;
        pd.depthStencil.depthWrite = false;
        pd.depthStencil.depthCompare = scene::kDepthCompare;
        state().blendedPipeline = device->createPipeline(pd);
    }
    // Entries outlive a device's release; material::prepare remakes their pipelines.
    static bool added = false;
    if (added)
        return;
    added = true;
    // The cut-out prepass needs no motion (M6.4): vsDepth.
    material::PassEntry entry;
    entry.pass = scene::kMaterialPass;
    entry.module = "standardscene";
    material::addEntry(material::standard::model(), entry);
    // M6.7: the scene's and the cut-out shading's entries without the local lights.
    entry.pass = scene::kUnlitPass;
    entry.fragmentEntry = "psMainUnlit";
    material::addEntry(material::standard::model(), entry);
    entry.pass = scene::kCutoutShadeUnlitPass;
    entry.fragmentEntry = "psShadeUnlit";
    material::addEntry(material::standard::model(), entry);
    entry.pass = scene::kCutoutDepthPass;
    entry.vertexEntry = "vsDepth";
    entry.fragmentEntry = "psDepth";
    material::addEntry(material::standard::model(), entry);
    entry.pass = scene::kCutoutShadePass;
    entry.vertexEntry = "vsMain";
    entry.fragmentEntry = "psShade";
    material::addEntry(material::standard::model(), entry);
    // The depth views (M6.5): the cut-out prepass's stages, the dither and the alpha test.
    entry.pass = scene::kDepthViewPass;
    entry.vertexEntry = "vsDepth";
    entry.fragmentEntry = "psDepth";
    material::addEntry(material::standard::model(), entry);
    // The local views (M6.7): each face's draws placed in its slot.
    entry.pass = scene::kLocalDepthPass;
    entry.vertexEntry = "vsLocal";
    entry.fragmentEntry = "psLocal";
    material::addEntry(material::standard::model(), entry);
    addBlendedModel(material::standard::model(), "standardblended");
    // The foliage surface (M5.4) likewise; every field set again, none carried over from the
    // standard model's last entry.
    entry.pass = scene::kMaterialPass;
    entry.module = "foliagescene";
    entry.vertexEntry = "vsMain";
    entry.fragmentEntry = "psMain";
    material::addEntry(material::foliage::model(), entry);
    entry.pass = scene::kUnlitPass;
    entry.fragmentEntry = "psMainUnlit";
    material::addEntry(material::foliage::model(), entry);
    entry.pass = scene::kCutoutShadeUnlitPass;
    entry.fragmentEntry = "psShadeUnlit";
    material::addEntry(material::foliage::model(), entry);
    entry.pass = scene::kCutoutDepthPass;
    entry.vertexEntry = "vsDepth";
    entry.fragmentEntry = "psDepth";
    material::addEntry(material::foliage::model(), entry);
    entry.pass = scene::kCutoutShadePass;
    entry.vertexEntry = "vsMain";
    entry.fragmentEntry = "psShade";
    material::addEntry(material::foliage::model(), entry);
    entry.pass = scene::kDepthViewPass;
    entry.vertexEntry = "vsDepth";
    entry.fragmentEntry = "psDepth";
    material::addEntry(material::foliage::model(), entry);
    entry.pass = scene::kLocalDepthPass;
    entry.vertexEntry = "vsLocal";
    entry.fragmentEntry = "psLocal";
    material::addEntry(material::foliage::model(), entry);
    addBlendedModel(material::foliage::model(), "foliageblended");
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
    s.binRecords.release(device);
    for (ViewOutput& v : s.views)
        v.release(device);
    s.overlayQuads.release(device);
    s.local.release(device);
    s.localPipeline = gfx::Pipeline();
    if (device)
        device->destroy(s.streamCounts);
    s.streamCounts = gfx::Buffer();
    s.streamCountsCapacity = 0;
    // Pipelines and bins go with the device; every mesh is binned again at the next cull.
    s.cullPipeline = gfx::Pipeline();
    s.blendedPipeline = s.sortCount = s.sortScan = s.sortScatter = s.sortEmit = gfx::Pipeline();
    s.bins.clear();
    s.binIndex.clear();
    s.binRecords.rows.clear();
    s.binRecords.isDirty.clear();
    s.drawOrder.clear();
    s.waterOrder.clear();
    s.binSpace = 0;
    s.rebuildBins = true;
    for (Mesh& m : s.meshes)
    {
        std::fill(m.bins.begin(), m.bins.end(), kStaleBin);
        for (auto& v : m.variantBins)
            v.clear();
    }
}

void setQuadWriter(QuadWriter writer, void* user)
{
    State& s = state();
    s.quadWriter = writer;
    s.quadUser = user;
}

bool wasVisible(InstanceId id)
{
    State& s = state();
    if (!instanceOf(id) || s.views.empty())
        return false;
    const std::vector<uint32_t>& bits = s.views[0].visibility;
    const uint32_t word = id.index / 32;
    return word < bits.size() && (bits[word] & (1u << (id.index % 32))) != 0;
}

Tables tables()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    Tables t;
    if (!device)
        return t;
    t.instanceBuffer = s.instanceRecords.buffer ? device->descriptor(s.instanceRecords.buffer) : 0u;
    t.dataBuffer = s.dataRows.buffer ? device->descriptor(s.dataRows.buffer) : 0u;
    t.instanceRows = static_cast<uint32_t>(s.instanceRecords.rows.size());
    return t;
}

Stats stats()
{
    return state().last;
}

} // namespace gpuscene
} // namespace rendvk
