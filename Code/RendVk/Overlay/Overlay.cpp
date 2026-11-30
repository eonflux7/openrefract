// rend-rewrite M5.7: the ground overlay (Overlay.h). Native (README, Rules).
#include "Overlay.h"

#include "Blocks.h"

#include "../D3D9Off/Bridge.h"
#include "../Material/Standard.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace rendvk {
namespace overlay {

namespace {

void logf(const char* format, ...)
{
    std::fputs("[rend-vk] overlay: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

constexpr gfx::Format kColourFormat = gfx::Format::rgba8Srgb;
constexpr gfx::Format kMaterialFormat = gfx::Format::rgba8Unorm;
constexpr uint8_t kAnisotropy = 16;
// The most rectangles a level keeps waiting before it redraws whole instead.
constexpr size_t kMaxPending = 16;

// Shaders/overlaywrite.slang, WritePush.
struct WritePush
{
    uint32_t meshTable;   // bindless buffer: the frame's OverlayMesh table
    uint32_t meshOffset;  // byte offset of the mesh's entry
    uint32_t materialBuffer;
    uint32_t materialAddress;
    float transform[3][4];  // columns: world x, y, z = dot((p, 1), column)
    float mapping[4];       // clip x = world x * x + y; clip y = world z * z + w
};
static_assert(sizeof(WritePush) <= 128, "WritePush fits the push constants");

// A rectangle of world texels of one level: [x0, x1) by [z0, z1).
struct Rect
{
    int32_t x0 = 0, z0 = 0, x1 = 0, z1 = 0;
    bool empty() const { return x1 <= x0 || z1 <= z0; }
    uint64_t area() const { return empty() ? 0 : uint64_t(x1 - x0) * uint64_t(z1 - z0); }
};

Rect intersect(const Rect& a, const Rect& b)
{
    Rect r;
    r.x0 = std::max(a.x0, b.x0);
    r.z0 = std::max(a.z0, b.z0);
    r.x1 = std::min(a.x1, b.x1);
    r.z1 = std::min(a.z1, b.z1);
    return r;
}

int32_t floorDiv(int32_t a, int32_t b)
{
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

int32_t floorMod(int32_t a, int32_t b)
{
    return a - floorDiv(a, b) * b;
}

struct Mesh
{
    uint32_t generation = 0;  // odd while alive
    MeshDesc desc;            // pieces point into `pieces`
    std::vector<Piece> pieces;
    std::string name;
};

struct Writer
{
    uint32_t generation = 0;  // odd while alive
    MeshId mesh;
    float transform[12] = {};
    int64_t order = 0;
    uint64_t sequence = 0;  // addition order, for equal orders
    // World x and z bounds of each piece, metres.
    std::vector<float> bounds;  // minX, minZ, maxX, maxZ per piece
    float worldMin[2] = {0.0f, 0.0f};
    float worldMax[2] = {0.0f, 0.0f};
};

struct Level
{
    int32_t originX = 0;  // the window's first world texel
    int32_t originZ = 0;
    bool valid = false;   // the window holds its writers
    std::vector<Rect> pending;  // world texels to redraw where the window is
};

struct View
{
    std::vector<Level> levels;
    gfx::Texture colour;    // 2D arrays, a layer per level
    gfx::Texture material;
    bool blockReady = false;
    uint32_t blockBuffer = 0;
    uint32_t blockOffset = 0;
};

struct State
{
    std::vector<Mesh> meshes;
    std::vector<Writer> writers;
    std::vector<uint32_t> order;  // live writers, drawing order
    bool orderDirty = false;
    uint64_t sequence = 0;
    bool enabled = true;
    View views[static_cast<uint32_t>(ViewSlot::count)];
    gfx::Pipeline pipeline;
    uint32_t sampler = 0;
    Stats frame;
    bool loggedModel = false;
};

State& state()
{
    static State s;
    return s;
}

bool alive(uint32_t generation)
{
    return (generation & 1u) != 0;
}

float texelOf(uint32_t level)
{
    return kFinestTexel * float(1u << level);
}

// The half of a window the ground samples before it hands over, metres.
float reachOf(uint32_t level)
{
    return (float(kLevelSize) * 0.5f - kEdgeTexels - kHandOverTexels) * texelOf(level);
}

Mesh* meshOf(MeshId id)
{
    State& s = state();
    if (id.index >= s.meshes.size() || s.meshes[id.index].generation != id.generation || !alive(id.generation))
        return nullptr;
    return &s.meshes[id.index];
}

Writer* writerOf(WriterId id)
{
    State& s = state();
    if (id.index >= s.writers.size() || s.writers[id.index].generation != id.generation || !alive(id.generation))
        return nullptr;
    return &s.writers[id.index];
}

// The world x and z bounds of a box in the mesh's space under a writer's transform.
void worldBounds(const float t[12], const float mn[3], const float mx[3], float out[4])
{
    const float c[3] = {(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f, (mn[2] + mx[2]) * 0.5f};
    const float e[3] = {(mx[0] - mn[0]) * 0.5f, (mx[1] - mn[1]) * 0.5f, (mx[2] - mn[2]) * 0.5f};
    for (int axis = 0; axis < 2; ++axis)
    {
        const int a = axis == 0 ? 0 : 2;  // world x, world z
        const float centre = c[0] * t[a] + c[1] * t[3 + a] + c[2] * t[6 + a] + t[9 + a];
        const float extent = e[0] * std::fabs(t[a]) + e[1] * std::fabs(t[3 + a]) + e[2] * std::fabs(t[6 + a]);
        out[axis] = centre - extent;
        out[2 + axis] = centre + extent;
    }
}

// A world rectangle in a level's texels, grown by one texel for the filter.
Rect texelRect(uint32_t level, float minX, float minZ, float maxX, float maxZ)
{
    const float t = texelOf(level);
    Rect r;
    r.x0 = int32_t(std::floor(minX / t)) - 1;
    r.z0 = int32_t(std::floor(minZ / t)) - 1;
    r.x1 = int32_t(std::ceil(maxX / t)) + 1;
    r.z1 = int32_t(std::ceil(maxZ / t)) + 1;
    return r;
}

Rect windowOf(const Level& l)
{
    Rect r;
    r.x0 = l.originX;
    r.z0 = l.originZ;
    r.x1 = l.originX + int32_t(kLevelSize);
    r.z1 = l.originZ + int32_t(kLevelSize);
    return r;
}

void addPending(Level& l, const Rect& r)
{
    if (!l.valid)
        return;  // drawn whole when it is first drawn
    const Rect clipped = intersect(r, windowOf(l));
    if (clipped.empty())
        return;
    if (l.pending.size() >= kMaxPending)
    {
        l.pending.clear();
        l.pending.push_back(windowOf(l));
        return;
    }
    l.pending.push_back(clipped);
}

// Every level of every view redraws the writer's rectangle.
void invalidateWriter(const Writer& w)
{
    State& s = state();
    for (View& v : s.views)
        for (uint32_t i = 0; i < v.levels.size(); ++i)
            addPending(v.levels[i], texelRect(i, w.worldMin[0], w.worldMin[1], w.worldMax[0], w.worldMax[1]));
}

void sortWriters()
{
    State& s = state();
    if (!s.orderDirty)
        return;
    s.order.clear();
    for (uint32_t i = 0; i < s.writers.size(); ++i)
        if (alive(s.writers[i].generation))
            s.order.push_back(i);
    std::sort(s.order.begin(), s.order.end(), [&](uint32_t a, uint32_t b) {
        const Writer& wa = s.writers[a];
        const Writer& wb = s.writers[b];
        return wa.order != wb.order ? wa.order < wb.order : wa.sequence < wb.sequence;
    });
    s.orderDirty = false;
}

void destroyLevels(View& v)
{
    gfx::Device* const device = bridge::device();
    if (device)
    {
        device->destroy(v.colour);
        device->destroy(v.material);
    }
    v.colour = gfx::Texture();
    v.material = gfx::Texture();
    v.levels.clear();
    v.blockReady = false;
}

// The level count that reaches past `range` metres.
uint32_t levelsFor(float range)
{
    uint32_t n = 1;
    while (n < gpu::kOverlayMaxLevels && reachOf(n - 1) < range)
        ++n;
    return n;
}

bool makeLevels(gfx::Device& device, View& v, uint32_t count)
{
    destroyLevels(v);
    gfx::TextureDesc td;
    td.format = kColourFormat;
    td.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::colorTarget;
    td.width = td.height = kLevelSize;
    td.layers = count;
    td.array = true;
    td.name = "overlay colour";
    v.colour = device.createTexture(td);
    td.format = kMaterialFormat;
    td.name = "overlay material";
    v.material = device.createTexture(td);
    if (!v.colour || !v.material)
    {
        destroyLevels(v);
        return false;
    }
    v.levels.assign(count, Level());
    const uint64_t bytes = uint64_t(kLevelSize) * kLevelSize * 8u * count;
    logf("%u levels of %u texels from %.0f cm to %.2f m a texel, reaching %.0f m; %.1f MB", count, kLevelSize,
         kFinestTexel * 100.0f, texelOf(count - 1), reachOf(count - 1), double(bytes) / (1024.0 * 1024.0));
    return true;
}

// Draws the writers' pieces that reach `rect` (world texels inside the level's window) into the open
// pass of level `level`, after clearing it.
void drawRect(gfx::CommandList& cmd, uint32_t level, const Rect& rect, const gfx::TransientAllocation& table,
              const std::vector<uint32_t>& meshRows)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const float t = texelOf(level);
    const int32_t n = int32_t(kLevelSize);
    // Split where the window wraps: each part has one shift between world and stored texels.
    int32_t xs[3] = {rect.x0, 0, rect.x1};
    int32_t zs[3] = {rect.z0, 0, rect.z1};
    const int32_t xWrap = (floorDiv(rect.x0, n) + 1) * n;
    const int32_t zWrap = (floorDiv(rect.z0, n) + 1) * n;
    const int xParts = xWrap < rect.x1 ? 2 : 1;
    const int zParts = zWrap < rect.z1 ? 2 : 1;
    if (xParts == 2)
        xs[1] = xWrap;
    else
        xs[1] = rect.x1;
    if (zParts == 2)
        zs[1] = zWrap;
    else
        zs[1] = rect.z1;
    const uint32_t materialBuffer = material::buffer();
    for (int xi = 0; xi < xParts; ++xi)
        for (int zi = 0; zi < zParts; ++zi)
        {
            Rect part;
            part.x0 = xs[xi];
            part.x1 = xs[xi + 1];
            part.z0 = zs[zi];
            part.z1 = zs[zi + 1];
            if (part.empty())
                continue;
            const int32_t shiftX = floorDiv(part.x0, n) * n;
            const int32_t shiftZ = floorDiv(part.z0, n) * n;
            gfx::Rect scissor;
            scissor.x = part.x0 - shiftX;
            scissor.y = part.z0 - shiftZ;
            scissor.width = uint32_t(part.x1 - part.x0);
            scissor.height = uint32_t(part.z1 - part.z0);
            gfx::ClearValues clear;
            clear.colour = true;
            clear.colourValue = gfx::Colour{0.0f, 0.0f, 0.0f, 0.0f};
            cmd.clear(clear, &scissor, 1);
            cmd.setScissor(scissor);
            s.frame.texels += part.area();

            const float minX = float(part.x0) * t, maxX = float(part.x1) * t;
            const float minZ = float(part.z0) * t, maxZ = float(part.z1) * t;
            WritePush push{};
            push.meshTable = device->descriptor(table.buffer);
            push.mapping[0] = 2.0f / (t * float(n));
            push.mapping[1] = -2.0f * float(shiftX) / float(n) - 1.0f;
            push.mapping[2] = 2.0f / (t * float(n));
            push.mapping[3] = -2.0f * float(shiftZ) / float(n) - 1.0f;
            bool pipelineSet = false;
            for (uint32_t wi : s.order)
            {
                const Writer& w = s.writers[wi];
                if (w.worldMax[0] < minX || w.worldMin[0] > maxX || w.worldMax[1] < minZ || w.worldMin[1] > maxZ)
                    continue;
                const Mesh* const m = meshOf(w.mesh);
                if (!m)
                    continue;
                bool indexSet = false;
                for (size_t p = 0; p < m->pieces.size(); ++p)
                {
                    const float* const b = &w.bounds[p * 4];
                    if (b[2] < minX || b[0] > maxX || b[3] < minZ || b[1] > maxZ)
                        continue;
                    const Piece& piece = m->pieces[p];
                    if (!piece.material || piece.indexCount == 0)
                        continue;
                    if (material::model(piece.material) != material::standard::model())
                    {
                        if (!s.loggedModel)
                            logf("%s: a piece's material is not a standard surface; not drawn (logged once)",
                                 m->name.c_str());
                        s.loggedModel = true;
                        continue;
                    }
                    if (!pipelineSet)
                    {
                        cmd.setPipeline(s.pipeline);
                        pipelineSet = true;
                    }
                    if (!indexSet)
                    {
                        cmd.setIndexBuffer(m->desc.indices.buffer, m->desc.indices.offset, gfx::IndexType::uint16);
                        indexSet = true;
                    }
                    push.meshOffset = uint32_t(table.offset) + meshRows[w.mesh.index] * gpu::kOverlayMeshRows * 16u;
                    push.materialBuffer = materialBuffer;
                    push.materialAddress = material::address(piece.material);
                    for (int c = 0; c < 3; ++c)
                    {
                        push.transform[c][0] = w.transform[c];
                        push.transform[c][1] = w.transform[3 + c];
                        push.transform[c][2] = w.transform[6 + c];
                        push.transform[c][3] = w.transform[9 + c];
                    }
                    cmd.pushConstants(&push, sizeof(push));
                    cmd.drawIndexed(piece.indexCount, 1, piece.firstIndex, piece.vertexOffset);
                    ++s.frame.draws;
                }
            }
        }
}

// The frame's mesh table: an OverlayMesh per live mesh; `rows` maps a mesh's index to its row.
bool writeMeshTable(gfx::Device& device, gfx::TransientAllocation& table, std::vector<uint32_t>& rows)
{
    State& s = state();
    std::vector<gpu::OverlayMesh> entries;
    rows.assign(s.meshes.size(), 0);
    for (uint32_t i = 0; i < s.meshes.size(); ++i)
    {
        const Mesh& m = s.meshes[i];
        if (!alive(m.generation))
            continue;
        gpu::OverlayMesh e{};
        e.vertices.x = m.desc.vertices.descriptor;
        e.vertices.y = uint32_t(m.desc.vertices.offset);
        auto attribute = [](const Attribute& a) {
            gpu::uint4 u{};
            u.x = a.offset;
            u.y = a.stride;
            u.z = uint32_t(a.type);
            return u;
        };
        e.position = attribute(m.desc.position);
        e.texcoord0 = attribute(m.desc.texcoord[0]);
        e.texcoord1 = attribute(m.desc.texcoord[1]);
        e.coverage = attribute(m.desc.coverage);
        e.scale.x = m.desc.positionScale[0];
        e.scale.y = m.desc.positionScale[1];
        e.scale.z = m.desc.positionScale[2];
        e.scale.w = m.desc.texcoordScale;
        rows[i] = uint32_t(entries.size());
        entries.push_back(e);
    }
    if (entries.empty())
        return false;
    table = device.transient(entries.size() * sizeof(gpu::OverlayMesh), 16);
    if (!table)
        return false;  // logged by the graphics layer
    std::memcpy(table.data, entries.data(), entries.size() * sizeof(gpu::OverlayMesh));
    return true;
}

} // namespace

MeshId addMesh(const MeshDesc& desc)
{
    const char* const name = desc.name ? desc.name : "(unnamed)";
    if (!desc.vertices || !desc.indices || desc.position.type == gfx::VertexElement::unused || !desc.pieces ||
        desc.pieceCount == 0)
    {
        logf("%s: a mesh needs vertices, positions, indices and pieces; not added", name);
        return MeshId();
    }
    State& s = state();
    uint32_t index = 0;
    while (index < s.meshes.size() && alive(s.meshes[index].generation))
        ++index;
    if (index == s.meshes.size())
        s.meshes.emplace_back();
    Mesh& m = s.meshes[index];
    m.generation += 1;  // odd: alive
    m.desc = desc;
    m.pieces.assign(desc.pieces, desc.pieces + desc.pieceCount);
    m.desc.pieces = m.pieces.data();
    m.name = name;
    m.desc.name = m.name.c_str();
    MeshId id;
    id.index = index;
    id.generation = m.generation;
    return id;
}

void removeMesh(MeshId id)
{
    Mesh* const m = meshOf(id);
    if (!m)
        return;
    State& s = state();
    for (uint32_t i = 0; i < s.writers.size(); ++i)
    {
        const Writer& w = s.writers[i];
        if (alive(w.generation) && w.mesh.index == id.index && w.mesh.generation == id.generation)
        {
            WriterId wid;
            wid.index = i;
            wid.generation = w.generation;
            removeWriter(wid);
        }
    }
    m->generation += 1;  // even: free
    m->pieces.clear();
    m->desc = MeshDesc();
}

bool setMaterial(MeshId id, uint32_t piece, material::Instance instance)
{
    Mesh* const m = meshOf(id);
    if (!m || piece >= m->pieces.size())
        return false;
    m->pieces[piece].material = instance;
    State& s = state();
    for (const Writer& w : s.writers)
        if (alive(w.generation) && w.mesh.index == id.index && w.mesh.generation == id.generation)
            invalidateWriter(w);
    return true;
}

WriterId addWriter(MeshId mesh, const float transform[12], int64_t order)
{
    const Mesh* const m = meshOf(mesh);
    if (!m)
        return WriterId();
    State& s = state();
    uint32_t index = 0;
    while (index < s.writers.size() && alive(s.writers[index].generation))
        ++index;
    if (index == s.writers.size())
        s.writers.emplace_back();
    Writer& w = s.writers[index];
    w.generation += 1;
    w.mesh = mesh;
    std::memcpy(w.transform, transform, sizeof(w.transform));
    w.order = order;
    w.sequence = s.sequence++;
    w.bounds.assign(m->pieces.size() * 4, 0.0f);
    w.worldMin[0] = w.worldMin[1] = 1e30f;
    w.worldMax[0] = w.worldMax[1] = -1e30f;
    for (size_t p = 0; p < m->pieces.size(); ++p)
    {
        float* const b = &w.bounds[p * 4];
        worldBounds(w.transform, m->pieces[p].boundsMin, m->pieces[p].boundsMax, b);
        w.worldMin[0] = std::min(w.worldMin[0], b[0]);
        w.worldMin[1] = std::min(w.worldMin[1], b[1]);
        w.worldMax[0] = std::max(w.worldMax[0], b[2]);
        w.worldMax[1] = std::max(w.worldMax[1], b[3]);
    }
    s.orderDirty = true;
    invalidateWriter(w);
    WriterId id;
    id.index = index;
    id.generation = w.generation;
    return id;
}

void removeWriter(WriterId id)
{
    Writer* const w = writerOf(id);
    if (!w)
        return;
    invalidateWriter(*w);
    w->generation += 1;
    w->bounds.clear();
    state().orderDirty = true;
}

void invalidate()
{
    for (View& v : state().views)
        for (Level& l : v.levels)
            if (l.valid)
            {
                l.pending.clear();
                l.pending.push_back(windowOf(l));
            }
}

void setEnabled(bool enabled)
{
    state().enabled = enabled;
}

bool enabled()
{
    return state().enabled;
}

void update(gfx::CommandList& cmd, const scene::View& view)
{
    State& s = state();
    View& v = s.views[static_cast<uint32_t>(ViewSlot::main)];
    v.blockReady = false;
    s.frame.levelsDrawn = s.frame.levelsWaiting = 0;
    s.frame.texels = 0;
    s.frame.draws = 0;
    gfx::Device* const device = bridge::device();
    if (!device || !s.pipeline || !s.enabled)
        return;
    sortWriters();
    if (s.order.empty())
        return;

    const uint32_t count = levelsFor(view.range > 0.0f ? view.range : view.farPlane);
    if (v.levels.size() != count && !makeLevels(*device, v, count))
    {
        static bool logged = false;
        if (!logged)
            logf("the levels could not be made; the ground draws without the overlay (logged once)");
        logged = true;
        return;
    }

    gfx::TransientAllocation table;
    std::vector<uint32_t> meshRows;
    bool tableWritten = false;
    uint64_t budget = kTexelsPerFrame;
    bool drewAny = false;
    const int32_t n = int32_t(kLevelSize);
    for (uint32_t li = 0; li < count; ++li)
    {
        Level& l = v.levels[li];
        const float t = texelOf(li);
        // The window: the camera within kSnap / 2 texels of its centre.
        const int32_t cx = floorDiv(int32_t(std::floor(view.position[0] / t)), int32_t(kSnap)) * int32_t(kSnap);
        const int32_t cz = floorDiv(int32_t(std::floor(view.position[2] / t)), int32_t(kSnap)) * int32_t(kSnap);
        const int32_t ox = cx + int32_t(kSnap / 2) - n / 2;
        const int32_t oz = cz + int32_t(kSnap / 2) - n / 2;
        Level next = l;
        next.originX = ox;
        next.originZ = oz;
        std::vector<Rect> rects;
        if (!l.valid || std::abs(ox - l.originX) >= n || std::abs(oz - l.originZ) >= n)
            rects.push_back(windowOf(next));
        else
        {
            const Rect win = windowOf(next);
            // The columns and rows the move uncovered.
            if (ox > l.originX)
                rects.push_back(intersect(win, Rect{l.originX + n, oz, ox + n, oz + n}));
            else if (ox < l.originX)
                rects.push_back(intersect(win, Rect{ox, oz, l.originX, oz + n}));
            if (oz > l.originZ)
                rects.push_back(intersect(win, Rect{ox, l.originZ + n, ox + n, oz + n}));
            else if (oz < l.originZ)
                rects.push_back(intersect(win, Rect{ox, oz, ox + n, l.originZ}));
            for (const Rect& p : l.pending)
                rects.push_back(intersect(win, p));
        }
        rects.erase(std::remove_if(rects.begin(), rects.end(), [](const Rect& r) { return r.empty(); }), rects.end());
        if (rects.empty())
        {
            l.originX = ox;  // a move of nothing new (cannot happen with whole steps) or no change
            l.originZ = oz;
            l.pending.clear();
            continue;
        }
        uint64_t cost = 0;
        for (const Rect& r : rects)
            cost += r.area();
        if (drewAny && cost > budget)
        {
            ++s.frame.levelsWaiting;
            continue;  // keeps its window and what it holds
        }
        if (!tableWritten)
        {
            if (!writeMeshTable(*device, table, meshRows))
                return;
            tableWritten = true;
        }
        gfx::PassDesc pass;
        pass.name = "overlay";
        pass.colourCount = 2;
        pass.colour[0].texture = v.colour;
        pass.colour[0].layer = li;
        pass.colour[1].texture = v.material;
        pass.colour[1].layer = li;
        if (!cmd.beginPass(pass))
        {
            cmd.endPass();
            return;
        }
        for (const Rect& r : rects)
            drawRect(cmd, li, r, table, meshRows);
        cmd.endPass();
        budget = cost > budget ? 0 : budget - cost;
        drewAny = true;
        ++s.frame.levelsDrawn;
        l.originX = ox;
        l.originZ = oz;
        l.valid = true;
        l.pending.clear();
    }

    // The view's block.
    gpu::OverlayView block{};
    block.counts.x = count;
    block.counts.y = kLevelSize;
    block.counts.z = device->descriptor(v.colour);
    block.counts.w = device->descriptor(v.material);
    block.params.x = s.sampler;
    block.shape.x = kFinestTexel;
    block.shape.y = kEdgeTexels;
    block.shape.z = kHandOverTexels;
    block.shape.w = float(kAnisotropy);
    bool any = false;
    for (uint32_t li = 0; li < count; ++li)
    {
        const Level& l = v.levels[li];
        const float t = texelOf(li);
        block.levels[li].x = float(l.originX) * t;
        block.levels[li].y = float(l.originZ) * t;
        block.levels[li].z = t;
        block.levels[li].w = l.valid ? 1.0f : 0.0f;
        any = any || l.valid;
    }
    if (!any)
        return;
    const gfx::TransientAllocation b = device->transient(sizeof(block), 16);
    if (!b)
        return;  // logged by the graphics layer
    std::memcpy(b.data, &block, sizeof(block));
    v.blockBuffer = device->descriptor(b.buffer);
    v.blockOffset = uint32_t(b.offset);
    v.blockReady = true;
}

bool viewBlock(ViewSlot slot, uint32_t& buffer, uint32_t& offset)
{
    const View& v = state().views[static_cast<uint32_t>(slot)];
    if (!v.blockReady || !state().enabled)
        return false;
    buffer = v.blockBuffer;
    offset = v.blockOffset;
    return true;
}

Stats stats()
{
    const State& s = state();
    Stats st = s.frame;
    st.meshes = st.writers = 0;
    for (const Mesh& m : s.meshes)
        st.meshes += alive(m.generation) ? 1u : 0u;
    for (const Writer& w : s.writers)
        st.writers += alive(w.generation) ? 1u : 0u;
    const View& v = s.views[static_cast<uint32_t>(ViewSlot::main)];
    st.levels = static_cast<uint32_t>(v.levels.size());
    st.bytes = uint64_t(kLevelSize) * kLevelSize * 8u * st.levels;
    return st;
}

void endFrame()
{
    gfx::Device* const device = bridge::device();
    if (!device)
        return;
    const Stats st = stats();
    if (!st.writers)
        return;
    device->addCount("overlay writers", st.writers);
    device->addCount("overlay levels drawn", st.levelsDrawn);
    device->addCount("overlay levels waiting", st.levelsWaiting);
    device->addCount("overlay texels", st.texels);
    device->addCount("overlay draws", st.draws);
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device)
        return;
    gfx::PipelineDesc p;
    p.module = "overlaywrite";
    p.vertexEntry = "vsWrite";
    p.fragmentEntry = "psWrite";
    p.cull = gfx::CullMode::none;
    p.colourCount = 2;
    p.colourFormats[0] = kColourFormat;
    p.colourFormats[1] = kMaterialFormat;
    for (int i = 0; i < 2; ++i)
    {
        // "Over", premultiplied: the colour by the coverage, the coverage accumulated.
        gfx::BlendState& b = p.blend[i];
        b.enable = true;
        b.srcColour = gfx::BlendFactor::srcAlpha;
        b.dstColour = gfx::BlendFactor::invSrcAlpha;
        b.srcAlpha = gfx::BlendFactor::one;
        b.dstAlpha = gfx::BlendFactor::invSrcAlpha;
    }
    p.name = "overlay write";
    s.pipeline = device->createPipeline(p);
    gfx::SamplerDesc sd;
    sd.mipFilter = gfx::MipFilter::none;
    sd.maxAnisotropy = kAnisotropy;
    s.sampler = device->sampler(sd);
}

void release()
{
    State& s = state();
    for (View& v : s.views)
        destroyLevels(v);
    s.pipeline = gfx::Pipeline();
}

} // namespace overlay
} // namespace rendvk
