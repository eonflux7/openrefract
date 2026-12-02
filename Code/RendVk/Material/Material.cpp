// rend-rewrite M3.3: the native material system; see Material.h.
#include "Material.h"

#include "Blocks.h"
#include "Check.h"
#include "Standard.h"
#include "TerrainSurface.h"

#include "../D3D9Off/Bridge.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace rendvk {
namespace material {

namespace {

constexpr uint32_t kRowBytes = gpu::kRowBytes;
constexpr uint32_t kMaxBlockBytes = 4096;
constexpr uint32_t kInitialRows = 16384;  // 256 KB: 2048 standard surfaces

struct Model
{
    const char* name = nullptr;
    uint32_t blockBytes = 0;
    std::vector<PassEntry> entries;
};

struct Slot
{
    ModelId model = kNoModel;
    State state;
    uint32_t row = 0;
    uint32_t generation = 1;
    bool live = false;
};

struct Data
{
    std::vector<Model> models;
    std::vector<PassDesc> passes;

    std::vector<Slot> slots;
    std::vector<uint32_t> freeSlots;
    uint32_t liveInstances = 0;

    // The CPU copy of the material buffer, in rows, and the rows freed per block size.
    std::vector<gpu::uint4> rows;
    std::map<uint32_t, std::vector<uint32_t>> freeRows;  // rows per block -> first rows
    uint32_t usedRows = 0;                               // rows held by live instances
    uint32_t dirtyBegin = 0;                             // rows to upload at flush: [begin, end)
    uint32_t dirtyEnd = 0;

    bool prepared = false;
    gfx::Buffer buffer;
    uint32_t capacityRows = 0;
    // Pipelines by key(), and the names they were made under (the device keeps the pointers).
    std::unordered_map<uint64_t, gfx::Pipeline> pipelines;
    std::deque<std::string> pipelineNames;
};

Data& data()
{
    static Data d;
    return d;
}

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    std::fputs("[rend-vk] material: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

uint64_t key(ModelId model, uint32_t pass, const State& state)
{
    return (uint64_t(model) << 32) | (uint64_t(pass) << 8) | (uint64_t(state.alpha) << 1) | (state.twoSided ? 1u : 0u);
}

int findPass(const char* name)
{
    const Data& d = data();
    if (!name)
        return -1;
    for (size_t i = 0; i < d.passes.size(); ++i)
        if (std::strcmp(d.passes[i].name, name) == 0)
            return static_cast<int>(i);
    return -1;
}

Slot* slot(Instance instance)
{
    Data& d = data();
    if (!instance || instance.index >= d.slots.size())
        return nullptr;
    Slot& s = d.slots[instance.index];
    return s.live && s.generation == instance.generation ? &s : nullptr;
}

void markDirty(uint32_t begin, uint32_t end)
{
    Data& d = data();
    if (d.dirtyBegin == d.dirtyEnd)
    {
        d.dirtyBegin = begin;
        d.dirtyEnd = end;
        return;
    }
    d.dirtyBegin = std::min(d.dirtyBegin, begin);
    d.dirtyEnd = std::max(d.dirtyEnd, end);
}

const char* alphaName(AlphaMode a)
{
    switch (a)
    {
    case AlphaMode::opaque: return "opaque";
    case AlphaMode::cutout: return "cutout";
    case AlphaMode::blended: return "blended";
    }
    return "?";
}

// Makes the pipelines of one model's entry for every state, if the device and the pass exist.
void makePipelines(ModelId model, const PassEntry& entry)
{
    Data& d = data();
    gfx::Device* const device = bridge::device();
    const int pass = findPass(entry.pass);
    if (!d.prepared || !device || pass < 0)
        return;
    const PassDesc& p = d.passes[pass];
    for (int a = 0; a < kAlphaModes; ++a)
        for (int sided = 0; sided < 2; ++sided)
        {
            State state;
            state.alpha = static_cast<AlphaMode>(a);
            state.twoSided = sided != 0;

            d.pipelineNames.push_back(std::string("material ") + d.models[model].name + " " + p.name + " " +
                                      alphaName(state.alpha) + (state.twoSided ? " two-sided" : ""));
            gfx::PipelineDesc pd;
            pd.name = d.pipelineNames.back().c_str();
            pd.module = entry.module;
            pd.vertexEntry = entry.vertexEntry;
            pd.fragmentEntry = entry.fragmentEntry;
            pd.topology = gfx::Topology::triangleList;
            pd.cull = state.twoSided ? gfx::CullMode::none : gfx::CullMode::back;
            pd.frontFace = gfx::FrontFace::clockwise;
            pd.colourCount = p.colourCount;
            for (uint32_t i = 0; i < p.colourCount; ++i)
            {
                pd.colourFormats[i] = p.colourFormats[i];
                if (p.targets[i] != TargetUse::shaded)
                {
                    if (p.targets[i] == TargetUse::none || state.alpha == AlphaMode::blended)
                        pd.blend[i].writeMask = 0;
                }
                else if (!p.colourWrites)
                    pd.blend[i].writeMask = 0;
                else if (p.ownBlend)
                    pd.blend[i] = p.blend;
                else if (state.alpha == AlphaMode::blended)
                {
                    gfx::BlendState& b = pd.blend[i];
                    b.enable = true;
                    b.srcColour = b.srcAlpha = gfx::BlendFactor::one;
                    b.dstColour = b.dstAlpha = gfx::BlendFactor::invSrcAlpha;
                }
            }
            pd.depthFormat = p.depthFormat;
            if (p.depthFormat != gfx::Format::undefined)
            {
                pd.depthStencil.depthTest = true;
                pd.depthStencil.depthWrite = p.depthWrites && (p.ownBlend || state.alpha != AlphaMode::blended);
                pd.depthStencil.depthCompare = p.depthCompare;
                pd.depthBiasConstant = p.depthBiasConstant;
                pd.depthBiasSlope = p.depthBiasSlope;
                pd.depthBiasClamp = p.depthBiasClamp;
            }
            const gfx::Pipeline made = device->createPipeline(pd);
            if (made)
                d.pipelines[key(model, static_cast<uint32_t>(pass), state)] = made;
        }
}

// Rows for a block of `count` rows: a freed run of that size, else the end of the buffer.
uint32_t allocateRows(uint32_t count)
{
    Data& d = data();
    auto it = d.freeRows.find(count);
    if (it != d.freeRows.end() && !it->second.empty())
    {
        const uint32_t row = it->second.back();
        it->second.pop_back();
        return row;
    }
    const uint32_t row = static_cast<uint32_t>(d.rows.size());
    d.rows.resize(d.rows.size() + count);
    return row;
}

} // namespace

ModelId registerModel(const ModelDesc& desc)
{
    Data& d = data();
    if (!desc.name || desc.blockBytes == 0 || desc.blockBytes % kRowBytes || desc.blockBytes > kMaxBlockBytes)
    {
        logf("model %s refused: block size %u is not a multiple of %u from %u to %u", desc.name ? desc.name : "(unnamed)",
             desc.blockBytes, kRowBytes, kRowBytes, kMaxBlockBytes);
        return kNoModel;
    }
    for (size_t i = 0; i < d.models.size(); ++i)
        if (std::strcmp(d.models[i].name, desc.name) == 0)
        {
            if (d.models[i].blockBytes == desc.blockBytes)
                return static_cast<ModelId>(i);
            logf("model %s refused: registered before with a block of %u bytes, now %u", desc.name,
                 d.models[i].blockBytes, desc.blockBytes);
            return kNoModel;
        }
    if (d.models.size() >= kNoModel)
        return kNoModel;
    Model m;
    m.name = desc.name;
    m.blockBytes = desc.blockBytes;
    d.models.push_back(m);
    return static_cast<ModelId>(d.models.size() - 1);
}

void registerPass(const PassDesc& desc)
{
    Data& d = data();
    if (!desc.name || desc.colourCount > gfx::kMaxColourTargets)
    {
        logf("pass %s refused: no name or more than %u colour targets", desc.name ? desc.name : "(unnamed)",
             gfx::kMaxColourTargets);
        return;
    }
    const int existing = findPass(desc.name);
    if (existing >= 0)
        d.passes[existing] = desc;
    else
        d.passes.push_back(desc);
}

void addEntry(ModelId model, const PassEntry& entry)
{
    Data& d = data();
    if (model >= d.models.size() || !entry.pass || !entry.module || !entry.vertexEntry)
    {
        logf("entry refused: unknown model %u, or no pass, module or vertex entry", unsigned(model));
        return;
    }
    std::vector<PassEntry>& entries = d.models[model].entries;
    bool replaced = false;
    for (PassEntry& e : entries)
        if (std::strcmp(e.pass, entry.pass) == 0)
        {
            e = entry;
            replaced = true;
        }
    if (!replaced)
        entries.push_back(entry);
    makePipelines(model, entry);
}

bool hasEntry(ModelId model, const char* pass)
{
    const Data& d = data();
    if (model >= d.models.size() || !pass)
        return false;
    for (const PassEntry& e : d.models[model].entries)
        if (e.pass && std::strcmp(e.pass, pass) == 0)
            return true;
    return false;
}

const char* modelName(ModelId model)
{
    const Data& d = data();
    return model < d.models.size() ? d.models[model].name : nullptr;
}

Instance create(ModelId model, const State& state, const void* block, uint32_t bytes, const char* name)
{
    Data& d = data();
    if (model >= d.models.size() || bytes != d.models[model].blockBytes || !block)
    {
        logf("instance %s refused: unknown model %u, or a block of %u bytes for one of %u", name ? name : "(unnamed)",
             unsigned(model), bytes, model < d.models.size() ? d.models[model].blockBytes : 0u);
        return Instance();
    }
    const uint32_t count = bytes / kRowBytes;
    const uint32_t row = allocateRows(count);
    std::memcpy(&d.rows[row], block, bytes);
    markDirty(row, row + count);

    uint32_t index;
    if (!d.freeSlots.empty())
    {
        index = d.freeSlots.back();
        d.freeSlots.pop_back();
    }
    else
    {
        index = static_cast<uint32_t>(d.slots.size());
        d.slots.push_back(Slot());
    }
    Slot& s = d.slots[index];
    s.model = model;
    s.state = state;
    s.row = row;
    s.live = true;
    ++d.liveInstances;
    d.usedRows += count;
    Instance h;
    h.index = index;
    h.generation = s.generation;
    return h;
}

bool update(Instance instance, const void* block, uint32_t bytes)
{
    Data& d = data();
    Slot* s = slot(instance);
    if (!s || !block || bytes != d.models[s->model].blockBytes)
    {
        logf("update refused: stale instance %u/%u, or a block of the wrong size (%u bytes)", instance.index,
             instance.generation, bytes);
        return false;
    }
    std::memcpy(&d.rows[s->row], block, bytes);
    markDirty(s->row, s->row + bytes / kRowBytes);
    return true;
}

void destroy(Instance instance)
{
    Data& d = data();
    Slot* s = slot(instance);
    if (!s)
        return;
    const uint32_t count = d.models[s->model].blockBytes / kRowBytes;
    d.freeRows[count].push_back(s->row);
    d.usedRows -= count;
    --d.liveInstances;
    s->live = false;
    if (++s->generation == 0)
        s->generation = 1;
    d.freeSlots.push_back(instance.index);
}

uint32_t address(Instance instance)
{
    const Slot* s = slot(instance);
    return s ? s->row : ~0u;
}

const void* block(Instance instance)
{
    const Slot* s = slot(instance);
    return s ? &data().rows[s->row] : nullptr;
}

ModelId model(Instance instance)
{
    const Slot* s = slot(instance);
    return s ? s->model : kNoModel;
}

State state(Instance instance)
{
    const Slot* s = slot(instance);
    return s ? s->state : State();
}

uint32_t buffer()
{
    gfx::Device* const device = bridge::device();
    return device ? device->descriptor(data().buffer) : 0;
}

gfx::Pipeline pipeline(ModelId model, const char* pass, const State& state)
{
    Data& d = data();
    const int p = findPass(pass);
    if (p >= 0)
    {
        const auto it = d.pipelines.find(key(model, static_cast<uint32_t>(p), state));
        if (it != d.pipelines.end())
            return it->second;
    }
    static std::map<uint64_t, bool> logged;
    const uint64_t k = key(model, p < 0 ? 0xFFFFFFu : static_cast<uint32_t>(p), state);
    if (!logged[k])
    {
        logged[k] = true;
        logf("no pipeline for model %s in pass %s (%s%s) (logged once)", modelName(model) ? modelName(model) : "?",
             pass ? pass : "?", alphaName(state.alpha), state.twoSided ? ", two-sided" : "");
    }
    return gfx::Pipeline();
}

void flush()
{
    Data& d = data();
    gfx::Device* const device = bridge::device();
    if (!d.prepared || !device)
        return;
    const uint32_t needed = static_cast<uint32_t>(d.rows.size());
    if (needed > d.capacityRows || !d.buffer)
    {
        // Grow: a buffer twice the size (or what is needed), filled from the CPU copy; the old one
        // goes once the frames in flight are done with it.
        uint32_t capacity = d.buffer ? d.capacityRows : kInitialRows;
        while (capacity < needed)
            capacity *= 2;
        gfx::BufferDesc bd;
        bd.size = uint64_t(capacity) * kRowBytes;
        bd.usage = gfx::BufferUsage::storage;
        bd.memory = gfx::Memory::gpu;
        bd.name = "material buffer";
        const gfx::Buffer grown = device->createBuffer(bd);
        if (!grown)
            return;  // logged by the graphics layer; the old buffer stays
        if (!d.rows.empty())
            device->upload(grown, 0, d.rows.data(), uint64_t(d.rows.size()) * kRowBytes);
        device->destroy(d.buffer);
        d.buffer = grown;
        if (d.capacityRows)
            logf("buffer grown to %u rows (%u KB) for %u instances", capacity, capacity * kRowBytes / 1024,
                 d.liveInstances);
        d.capacityRows = capacity;
        d.dirtyBegin = d.dirtyEnd = 0;
        return;
    }
    if (d.dirtyBegin < d.dirtyEnd)
        device->upload(d.buffer, uint64_t(d.dirtyBegin) * kRowBytes, &d.rows[d.dirtyBegin],
                       uint64_t(d.dirtyEnd - d.dirtyBegin) * kRowBytes);
    d.dirtyBegin = d.dirtyEnd = 0;
}

void prepare()
{
    Data& d = data();
    gfx::Device* const device = bridge::device();
    if (d.prepared || !device)
        return;
    d.prepared = true;
    standard::model();  // registers the native models
    terrain::model();
    flush();
    for (size_t m = 0; m < d.models.size(); ++m)
        for (const PassEntry& e : d.models[m].entries)
            makePipelines(static_cast<ModelId>(m), e);
    static bool checked = false;
    if (!checked)
    {
        checked = true;
        runCheck();
        runTerrainCheck();
    }
}

void release()
{
    Data& d = data();
    gfx::Device* const device = bridge::device();
    if (device)
        device->destroy(d.buffer);
    d.buffer = gfx::Buffer();
    d.capacityRows = 0;
    d.pipelines.clear();
    d.prepared = false;
    d.dirtyBegin = d.dirtyEnd = 0;  // the next prepare uploads everything into a new buffer
}

uint32_t colourDescriptor(gfx::Texture texture, const char* name, const char* what)
{
    if (!texture)
        return 0;
    gfx::Device* const device = bridge::device();
    const uint32_t index = device ? device->descriptor(texture, gfx::TextureView::srgb) : 0;
    if (index)
        return index;
    static unsigned refused = 0;
    if (++refused <= 8)
        std::fprintf(stderr,
                     "[rend-vk] material: %s's %s texture has no sRGB view (its format has no sRGB form); drawn "
                     "without it%s\n",
                     name ? name : "(unnamed)", what, refused == 8 ? " (further ones are not logged)" : "");
    std::fflush(stderr);
    return 0;
}

Stats stats()
{
    const Data& d = data();
    Stats s;
    s.models = static_cast<uint32_t>(d.models.size());
    s.instances = d.liveInstances;
    s.rows = d.usedRows;
    s.capacityRows = d.capacityRows;
    s.pipelines = static_cast<uint32_t>(d.pipelines.size());
    return s;
}

} // namespace material
} // namespace rendvk
