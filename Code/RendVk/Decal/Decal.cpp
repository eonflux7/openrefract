// rend-rewrite M5.8: projected decals (Decal.h). Native (README, Rules).
#include "Decal.h"

#include "../D3D9Off/Bridge.h"
#include "../Froxel/Froxel.h"
#include "../Material/Material.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <queue>
#include <vector>

namespace rendvk {
namespace decal {

namespace {

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    std::fputs("[rend-vk] decal: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

// Shaders/decalcull.slang, CullPush and CullConstants.
struct CullPush
{
    uint32_t frameBuffer;
    uint32_t frameOffset;
    uint32_t constants;
    uint32_t constantsOffset;
    uint32_t records;
    uint32_t order;
    uint32_t orderCount;
    uint32_t instances;
    uint32_t data;
    uint32_t instanceRows;
    uint32_t items;
    uint32_t bounds;
    uint32_t countBuffer;
    uint32_t countOffset;
    float time;
    uint32_t pad;
};
static_assert(sizeof(CullPush) == 64, "CullPush matches decalcull.slang");

struct CullConstants
{
    float planes[6][4];
};

struct Slot
{
    uint32_t generation = 0;
    bool live = false;
    gpuscene::InstanceId owner;
    uint32_t orderIndex = 0;  // its place in State::order
};

struct Expiry
{
    double time;
    DecalId id;
    bool operator>(const Expiry& other) const { return time > other.time; }
};

struct State
{
    std::vector<Slot> slots = std::vector<Slot>(kCapacity);
    std::vector<gpu::DecalRecord> records = std::vector<gpu::DecalRecord>(kCapacity);
    std::vector<uint32_t> freeSlots;
    std::vector<uint32_t> order;   // live slots, oldest first
    std::vector<uint32_t> dirty;   // slots whose record changed
    std::vector<bool> isDirty = std::vector<bool>(kCapacity, false);
    bool orderDirty = false;
    uint32_t attached = 0;         // live decals with an owner
    std::priority_queue<Expiry, std::vector<Expiry>, std::greater<Expiry>> expiries;
    double clock = 0.0;
    uint32_t added = 0;
    uint32_t recycled = 0;

    // The GPU side: the records and the order list (uploaded), the frame's items, their bounds and
    // their count (written by the pass), the grid's list.
    gfx::Buffer recordBuffer;
    gfx::Buffer orderBuffer;
    gfx::Buffer itemBuffer;
    gfx::Buffer boundsBuffer;
    gfx::Buffer countBuffer;
    froxel::List list;
    gfx::Pipeline pipeline;
    uint32_t sampler = 0;
    bool uploadAll = true;  // the buffers are new: every record and the order go up
    bool frameOn = false;   // frame() handed the surfaces this frame's list
    bool ready = false;
    bool enabled = true;

    State()
    {
        freeSlots.reserve(kCapacity);
        for (uint32_t i = kCapacity; i > 0; --i)
            freeSlots.push_back(i - 1);
        order.reserve(kCapacity);
    }
};

State& state()
{
    static State s;
    return s;
}

Slot* slotOf(DecalId id)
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

void drop(uint32_t index)
{
    State& s = state();
    Slot& slot = s.slots[index];
    if (!slot.live)
        return;
    slot.live = false;
    if (slot.owner)
        --s.attached;
    slot.owner = gpuscene::InstanceId();
    s.order.erase(s.order.begin() + slot.orderIndex);
    for (uint32_t i = slot.orderIndex; i < s.order.size(); ++i)
        s.slots[s.order[i]].orderIndex = i;
    s.orderDirty = true;
    s.freeSlots.push_back(index);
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
    s.recordBuffer = makeBuffer(*device, uint64_t(kCapacity) * sizeof(gpu::DecalRecord), "decal records");
    s.orderBuffer = makeBuffer(*device, uint64_t(kCapacity) * 4, "decal order");
    s.itemBuffer = makeBuffer(*device, uint64_t(kCapacity) * sizeof(gpu::DecalItem), "decal items");
    s.boundsBuffer = makeBuffer(*device, uint64_t(kCapacity) * sizeof(froxel::gpu::FroxelBounds), "decal bounds");
    s.countBuffer = makeBuffer(*device, 16, "decal count");
    if (!s.recordBuffer || !s.orderBuffer || !s.itemBuffer || !s.boundsBuffer || !s.countBuffer ||
        !s.list.reserve(kCapacity, "decal grid"))
        return false;  // logged by the graphics layer; release() drops what was made
    if (!s.pipeline)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "decalcull";
        cd.entry = "csCull";
        cd.name = "decal cull";
        s.pipeline = device->createComputePipeline(cd);
    }
    gfx::SamplerDesc sd;
    sd.addressU = gfx::AddressMode::clamp;
    sd.addressV = gfx::AddressMode::clamp;
    sd.addressW = gfx::AddressMode::clamp;
    sd.maxAnisotropy = 8;
    sd.detailBias = true;
    s.sampler = device->sampler(sd);
    s.uploadAll = true;
    s.ready = bool(s.pipeline);
    return s.ready;
}

} // namespace

DecalId add(const Desc& desc)
{
    State& s = state();
    if (!desc.place || !desc.colour)
    {
        logf("a decal without %s is not added", desc.place ? "a colour texture" : "a placement");
        return DecalId();
    }
    if (desc.owner && !gpuscene::alive(desc.owner))
        return DecalId();
    if (s.freeSlots.empty())
    {
        drop(s.order.front());  // the oldest makes room
        ++s.recycled;
    }
    const uint32_t index = s.freeSlots.back();
    s.freeSlots.pop_back();
    Slot& slot = s.slots[index];
    slot.generation += 1;
    if (slot.generation == 0)
        slot.generation = 1;
    slot.live = true;
    slot.owner = desc.owner;
    if (desc.owner)
        ++s.attached;
    slot.orderIndex = static_cast<uint32_t>(s.order.size());
    s.order.push_back(index);
    s.orderDirty = true;

    gpu::DecalRecord& r = s.records[index];
    r = gpu::DecalRecord{};
    const float* m = desc.place;
    for (int j = 0; j < 3; ++j)
    {
        float* const row = &r.place[j].x;
        row[0] = m[0 * 4 + j];
        row[1] = m[1 * 4 + j];
        row[2] = m[2 * 4 + j];
        row[3] = m[3 * 4 + j];
    }
    r.owner.x = desc.owner ? desc.owner.index : gpu::kDecalNoOwner;
    r.owner.y = desc.owner && desc.joint != kNoJoint ? desc.joint : gpu::kDecalNoJoint;
    r.textures.x = material::colourDescriptor(desc.colour, "decal", "colour");
    gfx::Device* const device = bridge::device();
    r.textures.y = desc.normal && device ? device->descriptor(desc.normal) : 0u;
    r.uv = {desc.uv[0], desc.uv[1], desc.uv[2], desc.uv[3]};
    r.colour = {desc.tint[0], desc.tint[1], desc.tint[2], desc.opacity};
    r.surface = {desc.roughness, desc.metalness, desc.normalStrength, 0.0f};
    const float degrees = 3.14159265f / 180.0f;
    r.fade = {std::cos(desc.fadeAngleStart * degrees), std::cos(desc.fadeAngleEnd * degrees), desc.fadeDistanceStart,
              desc.fadeDistanceEnd};
    r.time = {float(s.clock), std::max(desc.lifetime, 0.0f), std::max(desc.fadeOutAge, 0.0f), 0.0f};
    markDirty(index);
    ++s.added;

    const DecalId id{index, slot.generation};
    if (desc.lifetime > 0.0f)
        s.expiries.push(Expiry{s.clock + desc.lifetime, id});
    return id;
}

void remove(DecalId id)
{
    if (slotOf(id))
        drop(id.index);
}

bool alive(DecalId id)
{
    return slotOf(id) != nullptr;
}

void clear()
{
    State& s = state();
    while (!s.order.empty())
        drop(s.order.back());
    s.expiries = decltype(s.expiries)();
}

void setEnabled(bool enabled)
{
    state().enabled = enabled;
}

void advance(float seconds)
{
    State& s = state();
    if (seconds > 0.0f)
        s.clock += seconds;
    while (!s.expiries.empty() && s.expiries.top().time <= s.clock)
    {
        remove(s.expiries.top().id);
        s.expiries.pop();
    }
}

gpu::DecalFrame frame()
{
    State& s = state();
    gpu::DecalFrame f{};
    s.frameOn = false;
    if (s.order.empty() || !s.enabled || !makeBuffers())
        return f;
    gfx::Device* const device = bridge::device();
    f.list = s.list.block(device->descriptor(s.countBuffer), 0);
    f.items.x = device->descriptor(s.itemBuffer);
    f.items.y = s.sampler;
    s.frameOn = f.list.buffers.x != 0;
    return f;
}

void update(gfx::CommandList& cmd, const scene::View& view, const scene::FrameRef& frameRef,
            const froxel::gpu::FroxelGrid& grid)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    // Attached decals whose owner is gone (an owner normally removes its decals first).
    if (s.attached)
        for (size_t i = s.order.size(); i > 0; --i)
        {
            const uint32_t index = s.order[i - 1];
            if (s.slots[index].owner && !gpuscene::alive(s.slots[index].owner))
                drop(index);
        }
    if (device)
        device->addCount("decals live", s.order.size());
    if (!s.frameOn || !device || !makeBuffers())
        return;
    s.frameOn = false;

    // The changes: dirty records in runs, and the order list when it changed.
    if (s.uploadAll)
    {
        device->upload(s.recordBuffer, 0, s.records.data(), uint64_t(kCapacity) * sizeof(gpu::DecalRecord));
        s.orderDirty = true;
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
            device->upload(s.recordBuffer, uint64_t(s.dirty[i]) * sizeof(gpu::DecalRecord), &s.records[s.dirty[i]],
                           uint64_t(j - i) * sizeof(gpu::DecalRecord));
            i = j;
        }
    }
    for (uint32_t index : s.dirty)
        s.isDirty[index] = false;
    s.dirty.clear();
    if (s.orderDirty && !s.order.empty())
        device->upload(s.orderBuffer, 0, s.order.data(), uint64_t(s.order.size()) * 4);
    s.orderDirty = false;

    const gfx::TransientAllocation constants = device->transient(sizeof(CullConstants), 16);
    if (!constants)
        return;  // logged by the graphics layer
    CullConstants c{};
    scene::viewPlanes(view, c.planes);
    std::memcpy(constants.data, &c, sizeof(c));

    const gpuscene::Tables tables = gpuscene::tables();
    CullPush push{};
    push.frameBuffer = frameRef.buffer;
    push.frameOffset = frameRef.offset;
    push.constants = device->descriptor(constants.buffer);
    push.constantsOffset = static_cast<uint32_t>(constants.offset);
    push.records = device->descriptor(s.recordBuffer);
    push.order = device->descriptor(s.orderBuffer);
    push.orderCount = static_cast<uint32_t>(s.order.size());
    push.instances = tables.instanceBuffer;
    push.data = tables.dataBuffer;
    push.instanceRows = tables.instanceBuffer ? tables.instanceRows : 0u;
    push.items = device->descriptor(s.itemBuffer);
    push.bounds = device->descriptor(s.boundsBuffer);
    push.countBuffer = device->descriptor(s.countBuffer);
    push.countOffset = 0;
    push.time = float(s.clock);
    cmd.fill(s.countBuffer, 0, 16, 0);
    cmd.dispatch(s.pipeline, &push, sizeof(push), 1, 1, 1, "decal cull");
    s.list.bin(cmd, frameRef, grid, push.bounds, 0, push.countBuffer, 0);
}

void prepare()
{
    makeBuffers();
}

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gfx::Buffer* const buffers[] = {&s.recordBuffer, &s.orderBuffer, &s.itemBuffer, &s.boundsBuffer, &s.countBuffer};
    for (gfx::Buffer* b : buffers)
    {
        if (device)
            device->destroy(*b);
        *b = gfx::Buffer();
    }
    s.list.release();
    s.pipeline = gfx::Pipeline();
    s.sampler = 0;
    s.ready = false;
    s.frameOn = false;
}

Stats stats()
{
    State& s = state();
    Stats out;
    out.live = static_cast<uint32_t>(s.order.size());
    out.added = s.added;
    out.recycled = s.recycled;
    s.added = 0;
    s.recycled = 0;
    return out;
}

} // namespace decal
} // namespace rendvk
