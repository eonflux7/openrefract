// rend-rewrite M6.9: glare sprites (Glare.h). Native (README, Rules).
#include "Glare.h"

#include "../D3D9Off/Bridge.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

namespace rendvk {
namespace glare {

namespace {

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    std::fputs("[rend-vk] glare: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

// Shaders/glarevis.slang, VisPush.
struct VisPush
{
    uint32_t records;
    uint32_t list;
    uint32_t count;
    uint32_t visibility;
    uint32_t constants;
    uint32_t constantsOffset;
    uint32_t depth;   // the last frame's depth; 0: none, the visibilities are kept
    uint32_t width;
    uint32_t height;
    float dt;
    uint32_t pad0;
    uint32_t pad1;
};
static_assert(sizeof(VisPush) == 48, "VisPush matches glarevis.slang");

// Shaders/glarevis.slang, VisConstants: the last frame's camera, as its depth was drawn.
struct VisConstants
{
    float viewProjection[4][4];  // columns, y down
    float camera[4];             // xyz; w: the projection's p10
    float right[4];              // the camera's axes in the world; right[3]: the projection's p14
    float up[4];
};

// Shaders/glare.slang, DrawPush.
struct DrawPush
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t records;
    uint32_t list;
    uint32_t visibility;
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
};
static_assert(sizeof(DrawPush) == 32, "DrawPush matches glare.slang");

struct Slot
{
    uint32_t generation = 0;
    bool live = false;
    bool shown = true;
    Desc desc;
};

struct State
{
    std::vector<Slot> slots = std::vector<Slot>(kCapacity);
    std::vector<gpu::GlareRecord> records = std::vector<gpu::GlareRecord>(kCapacity);
    std::vector<uint32_t> freeSlots;
    std::vector<uint32_t> dirty;   // slots whose record changed
    std::vector<bool> isDirty = std::vector<bool>(kCapacity, false);
    std::vector<uint32_t> reset;   // slots added since the last update: their visibility starts at 0
    std::vector<uint32_t> list;    // the slots that draw this frame
    std::vector<uint32_t> uploadedList;
    uint32_t live = 0;
    float dt = 0.0f;
    uint32_t loggedDrawn = ~0u;  // the counts last logged
    uint32_t loggedLive = ~0u;

    gfx::Buffer recordBuffer;
    gfx::Buffer listBuffer;
    gfx::Buffer visibilityBuffer;
    gfx::Pipeline visPipeline;
    gfx::Pipeline drawPipeline;
    uint32_t sampler = 0;
    bool uploadAll = true;  // the buffers are new: every record goes up, every visibility starts at 0
    bool drawList = false;  // update() picked a list this frame
    bool ready = false;

    State()
    {
        freeSlots.reserve(kCapacity);
        for (uint32_t i = kCapacity; i > 0; --i)
            freeSlots.push_back(i - 1);
        list.reserve(kCapacity);
    }
};

State& state()
{
    static State s;
    return s;
}

Slot* slotOf(SpriteId id)
{
    State& s = state();
    if (!id || id.index >= kCapacity)
        return nullptr;
    Slot& slot = s.slots[id.index];
    return slot.live && slot.generation == id.generation ? &slot : nullptr;
}

void markDirty(uint32_t index)
{
    State& s = state();
    if (!s.isDirty[index])
    {
        s.isDirty[index] = true;
        s.dirty.push_back(index);
    }
}

// The record of `desc`, its texture's descriptor as the device names it now.
gpu::GlareRecord recordOf(const Desc& d)
{
    State& s = state();
    gpu::GlareRecord r{};
    float p[3] = {d.position[0], d.position[1], d.position[2]};
    if (d.atInfinity)
    {
        const float length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        const float inv = length > 0.0f ? 1.0f / length : 0.0f;
        p[0] *= inv;
        p[1] *= inv;
        p[2] *= inv;
    }
    r.place = {p[0], p[1], p[2], d.atInfinity ? 0.0f : 1.0f};
    r.size = {std::max(d.halfSize, 0.0f), std::max(d.testRadius, 0.0f), d.angleFadeScale, d.angleFadeOffset};
    r.colour = {std::max(d.colour[0], 0.0f), std::max(d.colour[1], 0.0f), std::max(d.colour[2], 0.0f),
                std::max(d.fadeTime, 0.0f)};
    gfx::Device* const device = bridge::device();
    r.refs.x = device && d.texture ? device->descriptor(d.texture, gfx::TextureView::srgb) : 0u;
    r.refs.y = s.sampler;
    return r;
}

// Writes the record of slot `index` again, and marks it when it changed.
void refresh(uint32_t index)
{
    State& s = state();
    const gpu::GlareRecord r = recordOf(s.slots[index].desc);
    if (std::memcmp(&r, &s.records[index], sizeof(r)) != 0)
    {
        s.records[index] = r;
        markDirty(index);
    }
}

bool sameDesc(const Desc& a, const Desc& b)
{
    return a.atInfinity == b.atInfinity && std::memcmp(a.position, b.position, sizeof(a.position)) == 0 &&
           a.halfSize == b.halfSize && a.testRadius == b.testRadius && a.texture.index == b.texture.index &&
           a.texture.generation == b.texture.generation && std::memcmp(a.colour, b.colour, sizeof(a.colour)) == 0 &&
           a.angleFadeScale == b.angleFadeScale && a.angleFadeOffset == b.angleFadeOffset &&
           a.fadeTime == b.fadeTime && a.owner.index == b.owner.index && a.owner.generation == b.owner.generation;
}

gfx::Buffer makeBuffer(gfx::Device& device, uint64_t size, const char* name)
{
    gfx::BufferDesc bd;
    bd.size = size;
    bd.usage = gfx::BufferUsage::storage;
    bd.memory = gfx::Memory::gpu;
    bd.name = name;
    return device.createBuffer(bd);
}

bool makeBuffers()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.ready)
        return true;
    if (!device)
        return false;
    s.recordBuffer = makeBuffer(*device, uint64_t(kCapacity) * sizeof(gpu::GlareRecord), "glare records");
    s.listBuffer = makeBuffer(*device, uint64_t(kCapacity) * 4, "glare list");
    s.visibilityBuffer = makeBuffer(*device, uint64_t(kCapacity) * 4, "glare visibility");
    if (!s.recordBuffer || !s.listBuffer || !s.visibilityBuffer)
        return false;  // logged by the graphics layer; release() drops what was made
    if (!s.visPipeline)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "glarevis";
        cd.entry = "csVisibility";
        cd.name = "glare visibility";
        s.visPipeline = device->createComputePipeline(cd);
    }
    if (!s.drawPipeline)
    {
        // Added over the scene, both faces, no depth test; the mask kept at its largest (Scene.h).
        gfx::PipelineDesc pd;
        pd.name = "glare";
        pd.module = "glare";
        pd.topology = gfx::Topology::triangleList;
        pd.cull = gfx::CullMode::none;
        scene::describeTargets(pd, scene::kWritesMask);
        gfx::BlendState& b = pd.blend[0];
        b.enable = true;
        b.srcColour = b.srcAlpha = gfx::BlendFactor::one;
        b.dstColour = b.dstAlpha = gfx::BlendFactor::one;
        pd.depthFormat = scene::kDepthFormat;
        pd.depthStencil.depthTest = false;
        pd.depthStencil.depthWrite = false;
        s.drawPipeline = device->createPipeline(pd);
    }
    gfx::SamplerDesc sd;
    sd.addressU = gfx::AddressMode::clamp;
    sd.addressV = gfx::AddressMode::clamp;
    sd.addressW = gfx::AddressMode::clamp;
    s.sampler = device->sampler(sd);
    s.uploadAll = true;
    s.uploadedList.clear();
    s.ready = bool(s.visPipeline) && bool(s.drawPipeline);
    return s.ready;
}

// Uploads the changed records and the list when it changed; resolves the textures again first, so
// a texture that was made again or got its image is followed.
void uploadChanges(gfx::Device& device)
{
    State& s = state();
    for (uint32_t index : s.list)
        refresh(index);
    if (s.uploadAll)
    {
        device.upload(s.recordBuffer, 0, s.records.data(), uint64_t(kCapacity) * sizeof(gpu::GlareRecord));
        s.uploadAll = false;
    }
    else if (!s.dirty.empty())
    {
        std::sort(s.dirty.begin(), s.dirty.end());
        size_t i = 0;
        while (i < s.dirty.size())
        {
            size_t j = i + 1;
            while (j < s.dirty.size() && s.dirty[j] == s.dirty[j - 1] + 1)
                ++j;
            device.upload(s.recordBuffer, uint64_t(s.dirty[i]) * sizeof(gpu::GlareRecord), &s.records[s.dirty[i]],
                          uint64_t(j - i) * sizeof(gpu::GlareRecord));
            i = j;
        }
    }
    for (uint32_t index : s.dirty)
        s.isDirty[index] = false;
    s.dirty.clear();
    if (s.list != s.uploadedList && !s.list.empty())
    {
        device.upload(s.listBuffer, 0, s.list.data(), uint64_t(s.list.size()) * 4);
        s.uploadedList = s.list;
    }
}

} // namespace

SpriteId add(const Desc& desc)
{
    State& s = state();
    if (s.freeSlots.empty())
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            logf("all %u sprites are taken; more are not added (logged once)", kCapacity);
        }
        return SpriteId();
    }
    const uint32_t index = s.freeSlots.back();
    s.freeSlots.pop_back();
    Slot& slot = s.slots[index];
    slot.generation += 1;
    if (slot.generation == 0)
        slot.generation = 1;
    slot.live = true;
    slot.shown = true;
    slot.desc = desc;
    ++s.live;
    s.records[index] = recordOf(desc);
    markDirty(index);
    s.reset.push_back(index);
    return SpriteId{index, slot.generation};
}

void set(SpriteId id, const Desc& desc)
{
    Slot* const slot = slotOf(id);
    if (!slot || sameDesc(slot->desc, desc))
        return;
    slot->desc = desc;
    refresh(id.index);
}

void setShown(SpriteId id, bool shown)
{
    if (Slot* const slot = slotOf(id))
        slot->shown = shown;
}

void remove(SpriteId id)
{
    State& s = state();
    Slot* const slot = slotOf(id);
    if (!slot)
        return;
    slot->live = false;
    slot->desc = Desc();
    --s.live;
    s.freeSlots.push_back(id.index);
}

bool alive(SpriteId id)
{
    return slotOf(id) != nullptr;
}

void advance(float seconds)
{
    if (seconds > 0.0f)
        state().dt += seconds;
}

void update(gfx::CommandList& cmd, const scene::View& view)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    (void)view;
    s.drawList = false;
    s.list.clear();
    const float dt = s.dt;
    s.dt = 0.0f;
    if (!s.live || !device || !makeBuffers())
        return;

    // The sprites that draw: shown, with an owner that is alive, shown and in the world layer.
    for (uint32_t i = 0; i < kCapacity; ++i)
    {
        const Slot& slot = s.slots[i];
        if (!slot.live || !slot.shown)
            continue;
        if (slot.desc.owner)
        {
            gpuscene::Layer layer;
            if (!gpuscene::shown(slot.desc.owner) || !gpuscene::layer(slot.desc.owner, layer) ||
                layer != gpuscene::Layer::world)
                continue;
        }
        s.list.push_back(i);
    }
    device->addCount("glare sprites", s.list.size());
    if (s.list.size() != s.loggedDrawn || s.live != s.loggedLive)
    {
        s.loggedDrawn = static_cast<uint32_t>(s.list.size());
        s.loggedLive = s.live;
        logf("%u of %u sprites draw", s.loggedDrawn, s.loggedLive);
    }

    // New slots, or every slot of new buffers, start unseen.
    if (s.uploadAll)
        cmd.fill(s.visibilityBuffer, 0, uint64_t(kCapacity) * 4, 0);
    else
        for (uint32_t index : s.reset)
            cmd.fill(s.visibilityBuffer, uint64_t(index) * 4, 4, 0);
    s.reset.clear();
    uploadChanges(*device);
    if (s.list.empty())
        return;
    s.drawList = true;

    const scene::PreviousDepth& previous = scene::previousDepth();
    const gfx::TransientAllocation constants = device->transient(sizeof(VisConstants), 16);
    if (!constants)
        return;  // logged by the graphics layer
    VisConstants c{};
    VisPush push{};
    if (previous.valid)
    {
        std::memcpy(c.viewProjection, previous.viewProjection, sizeof(c.viewProjection));
        std::memcpy(c.camera, previous.view.position, sizeof(previous.view.position));
        // The projection's depth terms: depth = p10 + p14 / distance along the view.
        c.camera[3] = previous.view.projection[10];
        c.right[3] = previous.view.projection[14];
        // The camera's axes: the world-to-view matrix's first two columns (row vectors).
        const float* const m = previous.view.worldToView;
        for (int k = 0; k < 3; ++k)
        {
            c.right[k] = m[k * 4 + 0];
            c.up[k] = m[k * 4 + 1];
        }
        push.depth = previous.depth;
        push.width = previous.width;
        push.height = previous.height;
    }
    std::memcpy(constants.data, &c, sizeof(c));
    push.records = device->descriptor(s.recordBuffer);
    push.list = device->descriptor(s.listBuffer);
    push.count = static_cast<uint32_t>(s.list.size());
    push.visibility = device->descriptor(s.visibilityBuffer);
    push.constants = device->descriptor(constants.buffer);
    push.constantsOffset = static_cast<uint32_t>(constants.offset);
    push.dt = dt;
    cmd.dispatch(s.visPipeline, &push, sizeof(push), push.count, 1, 1, "glare visibility");
}

void draw(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.drawList || !device || !s.ready)
        return;
    // What was set since update(): its records reach the GPU before the frame runs.
    uploadChanges(*device);
    const scene::FrameRef frame = scene::frame();
    DrawPush push{};
    push.frameBuffer = frame.buffer;
    push.frameOffset = frame.offset;
    push.records = device->descriptor(s.recordBuffer);
    push.list = device->descriptor(s.listBuffer);
    push.visibility = device->descriptor(s.visibilityBuffer);
    cmd.setPipeline(s.drawPipeline);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(6, static_cast<uint32_t>(s.list.size()));
}

void prepare()
{
    makeBuffers();
}

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gfx::Buffer* const buffers[] = {&s.recordBuffer, &s.listBuffer, &s.visibilityBuffer};
    for (gfx::Buffer* b : buffers)
    {
        if (device)
            device->destroy(*b);
        *b = gfx::Buffer();
    }
    s.visPipeline = gfx::Pipeline();
    s.drawPipeline = gfx::Pipeline();
    s.sampler = 0;
    s.ready = false;
    s.drawList = false;
    s.uploadedList.clear();
    for (uint32_t index : s.dirty)
        s.isDirty[index] = false;
    s.dirty.clear();
    s.reset.clear();
}

Stats stats()
{
    State& s = state();
    Stats out;
    out.live = s.live;
    out.drawn = static_cast<uint32_t>(s.list.size());
    return out;
}

} // namespace glare
} // namespace rendvk
