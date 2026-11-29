// rend-rewrite M2.9, M3.10: the terrain on the GPU; see Terrain.h.
#include "Terrain.h"

#include "../D3D9Off/Bridge.h"
#include "../Material/Material.h"
#include "../Scene/Scene.h"

#include <cstdio>
#include <cstring>

namespace rendvk {
namespace terrain {

namespace {

// The records Shaders/terrain.slang reads; every field is a 16-byte row.

struct GlobalsRecord
{
    float scale[4];            // primary x, y, z; patch size
    float secondaryScale[4];
    float camera[4];
    float morphLimits[3][4];
    float morphSelector[3][4];
    float morphAdder[9][4];    // [LOD * 3 + border code]
    uint32_t header[4];        // the material buffer, the patches' and the ring's instances; the ring's halves
};
static_assert(sizeof(GlobalsRecord) == 304, "GlobalsRecord matches terrain.slang");

struct PatchRecord
{
    uint32_t vertices[4];   // buffer, offset, stride
    float origin[4];
    material::gpu::TerrainTile tile;
    uint32_t baked[4];      // the lightmap
};
static_assert(sizeof(PatchRecord) == 80, "PatchRecord matches terrain.slang");

struct RingRecord
{
    uint32_t vertices[4];  // buffer, heights' offset, normals' offset, normal stride
    uint32_t grid[4];      // buffer, offset, stride
    float rowX[4];
    float rowZ[4];
    material::gpu::TerrainTile tile;
};
static_assert(sizeof(RingRecord) == 96, "RingRecord matches terrain.slang");

// Shaders/terrain.slang, Push.
struct Push
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t tableBuffer;
    uint32_t globalsOffset;
    uint32_t recordsOffset;
    uint32_t index;
    uint32_t lod;
    uint32_t pad;
};

struct State
{
    bool prepared = false;
    gfx::Pipeline patches;
    gfx::Pipeline ring;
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
    std::fprintf(stderr, "[rend-vk] terrain: %s (logged once)\n", what);
    std::fflush(stderr);
}

void copy4(float out[4], const float* in, int n)
{
    for (int i = 0; i < 4; ++i)
        out[i] = i < n ? in[i] : 0.0f;
}

// The row address of a material instance, or ~0u, logged once, if it has none.
uint32_t address(material::Instance instance, bool& logged, const char* what)
{
    const uint32_t a = material::address(instance);
    if (a == ~0u)
        logOnce(logged, what);
    return a;
}

GlobalsRecord globals(const Frame& f)
{
    GlobalsRecord g{};
    copy4(g.scale, f.primaryScale, 3);
    g.scale[3] = static_cast<float>(f.patchSize);
    copy4(g.secondaryScale, f.secondaryScale, 3);
    copy4(g.camera, f.camera, 4);
    for (int lod = 0; lod < 3; ++lod)
    {
        copy4(g.morphLimits[lod], f.morphLimits[lod], 2);
        copy4(g.morphSelector[lod], f.morphSelector[lod], 4);
        for (int border = 0; border < 3; ++border)
            copy4(g.morphAdder[lod * 3 + border], f.morphAdder[lod][border], 4);
    }
    g.header[0] = material::buffer();
    g.header[1] = material::address(f.patchMaterial);
    g.header[2] = material::address(f.ringMaterial);
    g.header[3] = f.halfFloatRing ? 1 : 0;
    return g;
}

} // namespace

gfx::PoolRange upload(const void* data, uint64_t size, const char* what)
{
    gfx::Device* const device = bridge::device();
    if (!device)
    {
        std::fprintf(stderr, "[rend-vk] terrain %s: no device, not loaded\n", what);
        return gfx::PoolRange();
    }
    gfx::PoolRange range = device->allocate(size, 16);
    if (!range)
    {
        std::fprintf(stderr, "[rend-vk] terrain %s: the pool refused %llu bytes, not loaded\n", what,
                     static_cast<unsigned long long>(size));
        return range;
    }
    if (!device->upload(range, 0, data, size))
    {
        device->free(range);
        std::fprintf(stderr, "[rend-vk] terrain %s: the upload failed, not loaded\n", what);
        return gfx::PoolRange();
    }
    return range;
}

void release(gfx::PoolRange& range)
{
    if (range)
        if (gfx::Device* const device = bridge::device())
            device->free(range);
    range = gfx::PoolRange();
}

void release(TerrainGeometry& g)
{
    release(g.lodIndices);
    release(g.sideVertices);
    release(g.sideIndices);
    release(g.cornerVertices);
    release(g.cornerIndices);
}

void release(PatchGeometry& g)
{
    release(g.vertices);
    g = PatchGeometry();
}

void release(RingPatchGeometry& g)
{
    release(g.vertices);
    g = RingPatchGeometry();
}

void logLoad(const TerrainGeometry& t, bool compact, uint32_t patches, uint64_t patchBytes, uint32_t ringPatches,
             uint64_t ringBytes)
{
    gfx::PoolStats pool;
    if (gfx::Device* const device = bridge::device())
        pool = device->poolStats();
    const double mb = 1024.0 * 1024.0;
    const uint64_t ringGrids = t.sideVertices.size + t.sideIndices.size + t.cornerVertices.size + t.cornerIndices.size;
    std::fprintf(stderr,
                 "[rend-vk] terrain: compact %d; %u patches, %.1f MB vertices; LOD indices %.1f MB; "
                 "%u surrounding patches, %.1f MB, ring grids %.1f MB; pool %u blocks, %u ranges, %.1f MB used\n",
                 compact ? 1 : 0, patches, static_cast<double>(patchBytes) / mb,
                 static_cast<double>(t.lodIndices.size) / mb, ringPatches, static_cast<double>(ringBytes) / mb,
                 static_cast<double>(ringGrids) / mb, pool.blocks, pool.ranges,
                 static_cast<double>(pool.usedBytes) / mb);
    std::fflush(stderr);
}

void drawPatches(gfx::CommandList& cmd, const Frame& f)
{
    State& s = state();
    if (f.ranges.empty() || !f.geometry || !f.geometry->lodIndices)
        return;
    gfx::Device* const device = bridge::device();
    if (!device || !s.prepared)
    {
        static bool logged = false;
        logOnce(logged, "no device or no pipelines; the terrain is not drawn");
        return;
    }
    static bool noMaterial = false;
    if (address(f.patchMaterial, noMaterial, "no terrain surface instance; the patches are not drawn") == ~0u)
        return;

    const uint64_t recordsOffset = (sizeof(GlobalsRecord) + 15u) & ~uint64_t(15u);
    const uint64_t size = recordsOffset + f.patches.size() * sizeof(PatchRecord);
    const gfx::TransientAllocation table = device->transient(size, 256);
    if (!table)
        return;  // logged by the graphics layer
    char* const base = static_cast<char*>(table.data);
    const GlobalsRecord g = globals(f);
    std::memcpy(base, &g, sizeof(g));
    PatchRecord* out = reinterpret_cast<PatchRecord*>(base + recordsOffset);
    for (const Patch& p : f.patches)
    {
        PatchRecord r{};
        if (p.geometry)
        {
            r.vertices[0] = p.geometry->vertices.descriptor;
            r.vertices[1] = static_cast<uint32_t>(p.geometry->vertices.offset);
            r.vertices[2] = p.geometry->stride;
        }
        r.origin[0] = p.origin[0];
        r.origin[1] = p.origin[1];
        r.tile = material::terrain::tile(p.tile, "terrain patch");
        r.baked[0] = device->descriptor(p.lightmap);
        *out++ = r;
    }

    const scene::FrameRef frame = scene::frame();
    Push push{frame.buffer, frame.offset, device->descriptor(table.buffer), static_cast<uint32_t>(table.offset),
              static_cast<uint32_t>(table.offset + recordsOffset), 0, 0, 0};
    cmd.setPipeline(s.patches);
    cmd.setIndexBuffer(f.geometry->lodIndices.buffer, f.geometry->lodIndices.offset, gfx::IndexType::uint16);
    for (const Range& r : f.ranges)
    {
        if (r.patch >= f.patches.size() || !f.patches[r.patch].geometry || !f.patches[r.patch].geometry->vertices)
            continue;
        push.index = r.patch;
        push.lod = r.lod;
        cmd.pushConstants(&push, sizeof(push));
        cmd.drawIndexed(r.indexCount, 1, r.firstIndex, 0);
    }
}

void drawRing(gfx::CommandList& cmd, const Frame& f)
{
    State& s = state();
    if (f.ring.empty() || !f.geometry)
        return;
    gfx::Device* const device = bridge::device();
    if (!device || !s.prepared)
        return;  // drawPatches logs it
    static bool noMaterial = false;
    if (address(f.ringMaterial, noMaterial, "no terrain surface instance for the ring; it is not drawn") == ~0u)
        return;

    const uint64_t recordsOffset = (sizeof(GlobalsRecord) + 15u) & ~uint64_t(15u);
    const uint64_t size = recordsOffset + f.ring.size() * sizeof(RingRecord);
    const gfx::TransientAllocation table = device->transient(size, 256);
    if (!table)
        return;
    char* const base = static_cast<char*>(table.data);
    const GlobalsRecord g = globals(f);
    std::memcpy(base, &g, sizeof(g));
    RingRecord* out = reinterpret_cast<RingRecord*>(base + recordsOffset);
    for (const RingPatch& p : f.ring)
    {
        RingRecord r{};
        const gfx::PoolRange& grid = p.corner ? f.geometry->cornerVertices : f.geometry->sideVertices;
        if (p.geometry)
        {
            r.vertices[0] = p.geometry->vertices.descriptor;
            r.vertices[1] = static_cast<uint32_t>(p.geometry->vertices.offset);
            r.vertices[2] = static_cast<uint32_t>(p.geometry->vertices.offset) + p.geometry->normalOffset;
            r.vertices[3] = p.geometry->normalStride;
        }
        r.grid[0] = grid.descriptor;
        r.grid[1] = static_cast<uint32_t>(grid.offset);
        r.grid[2] = f.halfFloatRing ? 8u : 12u;
        // world x = x * m00 + z * m10 + m30, world z = x * m01 + z * m11 + m31
        r.rowX[0] = p.placement[0];
        r.rowX[1] = p.placement[4];
        r.rowX[2] = p.placement[12];
        r.rowZ[0] = p.placement[1];
        r.rowZ[1] = p.placement[5];
        r.rowZ[2] = p.placement[13];
        r.tile = material::terrain::tile(p.tile, "terrain ring patch");
        *out++ = r;
    }

    const scene::FrameRef frame = scene::frame();
    Push push{frame.buffer, frame.offset, device->descriptor(table.buffer), static_cast<uint32_t>(table.offset),
              static_cast<uint32_t>(table.offset + recordsOffset), 0, 0, 0};
    cmd.setPipeline(s.ring);
    for (uint32_t i = 0; i < f.ring.size(); ++i)
    {
        const RingPatch& p = f.ring[i];
        const gfx::PoolRange& grid = p.corner ? f.geometry->cornerVertices : f.geometry->sideVertices;
        const gfx::PoolRange& indices = p.corner ? f.geometry->cornerIndices : f.geometry->sideIndices;
        if (!p.geometry || !p.geometry->vertices || !grid || !indices)
            continue;
        cmd.setIndexBuffer(indices.buffer, indices.offset, gfx::IndexType::uint16);
        push.index = i;
        cmd.pushConstants(&push, sizeof(push));
        cmd.drawIndexed(static_cast<uint32_t>(indices.size / 2), 1, 0, 0);
    }
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.prepared || !device)
        return;
    s.prepared = true;

    // Retail's terrain passes cull clockwise faces (CullMode = CW): the front faces are the
    // counter-clockwise ones. Depth is written: one pass draws the terrain.
    for (int i = 0; i < 2; ++i)
    {
        gfx::PipelineDesc pd;
        pd.name = i == 0 ? "terrain patches" : "terrain ring";
        pd.module = "terrain";
        pd.vertexEntry = i == 0 ? "vsPatch" : "vsRing";
        pd.fragmentEntry = i == 0 ? "psPatch" : "psRing";
        pd.topology = gfx::Topology::triangleList;
        pd.cull = gfx::CullMode::back;
        pd.frontFace = gfx::FrontFace::counterClockwise;
        pd.colourCount = 1;
        pd.colourFormats[0] = scene::kColourFormat;
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = true;
        pd.depthStencil.depthWrite = true;
        pd.depthStencil.depthCompare = scene::kDepthCompare;
        (i == 0 ? s.patches : s.ring) = device->createPipeline(pd);
    }
}

} // namespace terrain
} // namespace rendvk
