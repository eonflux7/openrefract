// rend-rewrite M5.12: impostors; see Impostor.h.
#include "Impostor.h"

#include "Blocks.h"
#include "../Screen/Screen.h"
#include "../Gfx/Device.h"
#include "../Material/Foliage.h"
#include "../Material/Standard.h"
#include "../Scene/Scene.h"
#include "../Texture/Coverage.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace rendvk {
namespace impostor {

namespace {

constexpr uint32_t kAtlasTexels = kGrid * kFrameTexels;
// Mips down to views of 3 by 3 texels: every texel of a mip lies in one view.
constexpr uint32_t kMips = 5;
static_assert((kFrameTexels >> (kMips - 1)) >= 2 && (kFrameTexels % (1u << (kMips - 1))) == 0,
              "each mip's views are whole texels");

// Both atlases of one impostor with their mips (a third more than the top level).
constexpr uint64_t kAtlasBytes = 2ull * 4ull * kAtlasTexels * kAtlasTexels * 4ull / 3ull;

struct Impostor
{
    uint32_t generation = 0;  // odd while alive
    Desc desc;
    std::string name;
    material::Instance material;
    gfx::Texture albedo;
    gfx::Texture normal;
    gpuscene::MeshId mesh;
    uint32_t variant = 0;
    gpuscene::InstanceId instance;  // the hidden instance a queued bake draws
    bool queued = false;
    bool seen = false;  // queued before the last update, so its instance's records are uploaded
    bool baked = false;
};

// The mip pass's push constants (impostormip.slang).
struct MipPush
{
    uint32_t albedoSource;  // the textures' sampled views (bindless), read at mip `mip - 1`
    uint32_t normalSource;
    uint32_t albedoTarget;  // mip `mip`'s storage views
    uint32_t normalTarget;
    uint32_t mip;
    uint32_t size;  // mip `mip`'s size in texels
    uint32_t pad[2];
};

struct State
{
    std::vector<Impostor> impostors;
    std::vector<uint32_t> free;
    std::vector<uint32_t> queue;
    mesh::Geometry quad;
    gfx::Texture depth;
    gfx::Pipeline mips;
    uint32_t sampler = 0;
    uint32_t live = 0;
    Stats totals;
    std::vector<material::ModelId> missing;  // models without a bake entry, logged
    std::vector<uint32_t> perModelLogged;
};

State& state()
{
    static State s;
    return s;
}

bool isAlive(const Impostor& imp)
{
    return (imp.generation & 1u) != 0;
}

void logf(const char* format, ...)
{
    std::fprintf(stderr, "[rend-vk] impostor: ");
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
}

material::ModelId model()
{
    static material::ModelId id = material::kNoModel;
    if (id == material::kNoModel)
    {
        material::ModelDesc d;
        d.name = "impostor surface";
        d.blockBytes = sizeof(gpu::ImpostorSurface);
        id = material::registerModel(d);
    }
    return id;
}

Impostor* impostorOf(Id id)
{
    State& s = state();
    if (!id || id.index >= s.impostors.size() || s.impostors[id.index].generation != id.generation)
        return nullptr;
    return &s.impostors[id.index];
}

gpu::ImpostorSurface block(const Impostor& imp)
{
    State& s = state();
    gfx::Device* const device = rendvk::device();
    const Desc& d = imp.desc;
    gpu::ImpostorSurface b{};
    b.sphere = {d.centre[0], d.centre[1], d.centre[2], d.radius};
    b.grid = {float(kGrid), d.hemisphere ? 1.0f : 0.0f, d.alphaCutoff, imp.baked ? 1.0f : 0.0f};
    b.atlas = {float(kFrameTexels), float(kAtlasTexels), float(kMips), 0.0f};
    b.surface = {d.roughness, d.specularOcclusion, 0.0f, 0.0f};
    b.transmission = {d.transmissionColour[0], d.transmissionColour[1], d.transmissionColour[2], 0.0f};
    if (device && imp.baked)
    {
        if (!s.sampler)
        {
            gfx::SamplerDesc sd;
            sd.addressU = sd.addressV = sd.addressW = gfx::AddressMode::clamp;
            s.sampler = device->sampler(sd);
        }
        b.maps = {device->descriptor(imp.albedo), device->descriptor(imp.normal), s.sampler, 0u};
    }
    return b;
}

// The direction of grid point (i, j) from the sphere's centre towards its view's camera: octahedral
// over the upper hemisphere (rotated by 45 degrees so that it fills the square) or the whole sphere.
// Shaders/impostorscene.slang has the same mapping and its inverse.
void gridDirection(uint32_t i, uint32_t j, bool hemisphere, float out[3])
{
    const float u = 2.0f * float(i) / float(kGrid - 1) - 1.0f;
    const float v = 2.0f * float(j) / float(kGrid - 1) - 1.0f;
    float x, y, z;
    if (hemisphere)
    {
        x = 0.5f * (u + v);
        z = 0.5f * (u - v);
        y = 1.0f - std::fabs(x) - std::fabs(z);
    }
    else
    {
        x = u;
        z = v;
        y = 1.0f - std::fabs(x) - std::fabs(z);
        if (y < 0.0f)
        {
            const float ox = x;
            x = (1.0f - std::fabs(z)) * (ox >= 0.0f ? 1.0f : -1.0f);
            z = (1.0f - std::fabs(ox)) * (z >= 0.0f ? 1.0f : -1.0f);
        }
    }
    const float length = std::sqrt(x * x + y * y + z * z);
    out[0] = x / length;
    out[1] = y / length;
    out[2] = z / length;
}

void cross(const float a[3], const float b[3], float out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

void normalise(float v[3])
{
    const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (length > 0.0f)
        for (int k = 0; k < 3; ++k)
            v[k] /= length;
}

// The view of grid direction `dir`: an orthographic camera at the sphere's centre plus 2 r dir,
// looking at the centre, its picture the sphere's square; depth from the sphere's near side (1,
// reverse-Z) to its far side (0). The basis is the shader's (impostorscene.slang, frameBasis).
scene::View frameView(const Desc& d, const float dir[3])
{
    const float r = d.radius;
    const float eye[3] = {d.centre[0] + 2.0f * r * dir[0], d.centre[1] + 2.0f * r * dir[1], d.centre[2] + 2.0f * r * dir[2]};
    const float zAxis[3] = {-dir[0], -dir[1], -dir[2]};
    const float up[3] = {0.0f, std::fabs(dir[1]) > 0.999f ? 0.0f : 1.0f, std::fabs(dir[1]) > 0.999f ? 1.0f : 0.0f};
    float xAxis[3], yAxis[3];
    cross(up, zAxis, xAxis);
    normalise(xAxis);
    cross(zAxis, xAxis, yAxis);
    const float worldToView[16] = {
        xAxis[0], yAxis[0], zAxis[0], 0.0f,
        xAxis[1], yAxis[1], zAxis[1], 0.0f,
        xAxis[2], yAxis[2], zAxis[2], 0.0f,
        -(xAxis[0] * eye[0] + xAxis[1] * eye[1] + xAxis[2] * eye[2]),
        -(yAxis[0] * eye[0] + yAxis[1] * eye[1] + yAxis[2] * eye[2]),
        -(zAxis[0] * eye[0] + zAxis[1] * eye[1] + zAxis[2] * eye[2]), 1.0f};
    // D3D9's orthographic LH projection of a 2r square from r to 3r.
    const float nearPlane = r, farPlane = 3.0f * r;
    const float projection[16] = {
        1.0f / r, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f / r, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f / (farPlane - nearPlane), 0.0f,
        0.0f, 0.0f, nearPlane / (nearPlane - farPlane), 1.0f};
    return scene::makeView(worldToView, projection, eye, nearPlane, farPlane, true);
}

bool makeTargets(gfx::Device& device, Impostor& imp, gfx::Texture& albedo, gfx::Texture& normal)
{
    State& s = state();
    gfx::TextureDesc td;
    td.format = gfx::Format::rgba8Unorm;
    td.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::colorTarget | gfx::TextureUsage::storage |
               gfx::TextureUsage::copySource;
    td.width = td.height = kAtlasTexels;
    td.mipLevels = kMips;
    const std::string albedoName = "impostor " + imp.name;
    td.name = albedoName.c_str();
    albedo = device.createTexture(td);
    const std::string normalName = "impostor normals " + imp.name;
    td.name = normalName.c_str();
    normal = device.createTexture(td);
    if (!s.depth)
    {
        gfx::TextureDesc dd;
        dd.format = gfx::Format::d32Float;
        dd.usage = gfx::TextureUsage::depthTarget;
        dd.width = dd.height = kAtlasTexels;
        dd.name = "impostor bake depth";
        s.depth = device.createTexture(dd);
    }
    if (!albedo || !normal || !s.depth)
    {
        device.destroy(albedo);
        device.destroy(normal);
        albedo = normal = gfx::Texture();
        return false;  // logged by the graphics layer
    }
    return true;
}

// Draws the impostor's views into fresh targets, gives them mips and swaps them in.
bool bakeOne(gfx::CommandList& cmd, gfx::Device& device, Impostor& imp)
{
    State& s = state();
    gfx::Texture albedo, normal;
    if (!s.mips || !makeTargets(device, imp, albedo, normal))
        return false;
    gfx::PassDesc pass;
    pass.name = "impostor bake";
    pass.colourCount = 2;
    pass.colour[0].texture = albedo;
    pass.colour[0].load = gfx::LoadOp::clear;
    pass.colour[0].clear = gfx::Colour{0.0f, 0.0f, 0.0f, 0.0f};
    pass.colour[1].texture = normal;
    pass.colour[1].load = gfx::LoadOp::clear;
    pass.colour[1].clear = gfx::Colour{0.5f, 0.5f, 0.0f, 0.0f};
    pass.depth.texture = s.depth;
    pass.depth.depthLoad = gfx::LoadOp::clear;
    pass.depth.clearDepth = 0.0f;  // reverse-Z: far
    uint32_t parts = 0;
    if (cmd.beginPass(pass))
    {
        for (uint32_t j = 0; j < kGrid; ++j)
            for (uint32_t i = 0; i < kGrid; ++i)
            {
                float dir[3];
                gridDirection(i, j, imp.desc.hemisphere, dir);
                const scene::View view = frameView(imp.desc, dir);
                const scene::FrameRef frame = scene::bakeFrame(view, kFrameTexels, kFrameTexels);
                gfx::Viewport vp;
                vp.x = float(i * kFrameTexels);
                vp.y = float(j * kFrameTexels);
                vp.width = vp.height = float(kFrameTexels);
                cmd.setViewport(vp);
                gfx::Rect rect;
                rect.x = int32_t(i * kFrameTexels);
                rect.y = int32_t(j * kFrameTexels);
                rect.width = rect.height = kFrameTexels;
                cmd.setScissor(rect);
                parts = gpuscene::drawInstance(cmd, imp.instance, kBakePass, frame);
            }
    }
    cmd.endPass();
    for (uint32_t mip = 1; mip < kMips; ++mip)
    {
        MipPush push{};
        push.albedoSource = device.descriptor(albedo);
        push.normalSource = device.descriptor(normal);
        push.albedoTarget = device.storageDescriptor(albedo, mip);
        push.normalTarget = device.storageDescriptor(normal, mip);
        push.mip = mip;
        push.size = kAtlasTexels >> mip;
        cmd.dispatch(s.mips, &push, sizeof(push), (push.size + 7) / 8, (push.size + 7) / 8, 1, "impostor mips");
    }
    coverage::preserve(albedo, imp.desc.alphaCutoff, imp.name.c_str());
    if (!imp.albedo)
        s.totals.atlasBytes += kAtlasBytes;
    device.destroy(imp.albedo);
    device.destroy(imp.normal);
    imp.albedo = albedo;
    imp.normal = normal;
    imp.baked = true;
    const gpu::ImpostorSurface b = block(imp);
    material::update(imp.material, &b, sizeof(b));
    ++s.totals.baked;
    if (s.totals.baked <= 4 || s.totals.baked % 32 == 0)
        logf("%s baked: %u views of %u parts, %ux%u texels, %u mips (%u bakes, %u live, %.1f MB)", imp.name.c_str(),
             kGrid * kGrid, parts, kAtlasTexels, kAtlasTexels, kMips, s.totals.baked, s.live,
             double(s.totals.atlasBytes) / (1024.0 * 1024.0));
    return parts > 0;
}

} // namespace

Id create(const Desc& desc)
{
    State& s = state();
    if (!(desc.radius > 0.0f))
    {
        logf("%s not made: a sphere without a radius", desc.name ? desc.name : "?");
        return Id();
    }
    uint32_t index;
    if (!s.free.empty())
    {
        index = s.free.back();
        s.free.pop_back();
    }
    else
    {
        index = static_cast<uint32_t>(s.impostors.size());
        s.impostors.emplace_back();
    }
    Impostor& imp = s.impostors[index];
    const uint32_t generation = imp.generation + 1;
    imp = Impostor();
    imp.generation = generation;
    imp.desc = desc;
    imp.name = desc.name ? desc.name : "?";
    imp.desc.name = nullptr;
    const gpu::ImpostorSurface b = block(imp);
    material::State state;
    state.alpha = material::AlphaMode::cutout;
    state.twoSided = true;
    state.decals = false;
    imp.material = material::create(model(), state, &b, sizeof(b), imp.name.c_str());
    ++s.live;
    s.totals.impostors = s.live;
    return Id{index, generation};
}

material::Instance materialOf(Id id)
{
    const Impostor* const imp = impostorOf(id);
    return imp ? imp->material : material::Instance();
}

float levelError(float radius)
{
    return radius / kPixels;
}

const mesh::Geometry* quad()
{
    State& s = state();
    if (s.quad.vertices)
        return &s.quad;
    struct Vertex
    {
        float position[3];
        float uv[2];
    };
    const Vertex vertices[4] = {{{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f}},
                                {{1.0f, -1.0f, 0.0f}, {1.0f, 0.0f}},
                                {{1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}},
                                {{-1.0f, 1.0f, 0.0f}, {0.0f, 1.0f}}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    mesh::Stream& stream = s.quad.streams[0];
    stream = mesh::Stream();
    stream.add(mesh::Usage::position, 0, gfx::VertexElement::float3, 0);
    stream.add(mesh::Usage::texcoord, 0, gfx::VertexElement::float2, 12);
    uint64_t size = 0;
    mesh::place(stream, size, 4, sizeof(Vertex));
    s.quad.vertices = mesh::upload(vertices, size, "impostor quad");
    s.quad.indices = mesh::upload(indices, sizeof(indices), "impostor quad");
    if (!s.quad.vertices || !s.quad.indices)
    {
        mesh::release(s.quad);
        return nullptr;
    }
    s.quad.vertexCount = 4;
    s.quad.indexCount = 6;
    return &s.quad;
}

void bake(Id id, gpuscene::MeshId mesh, uint32_t variant)
{
    State& s = state();
    Impostor* const imp = impostorOf(id);
    if (!imp)
        return;
    if (imp->instance && (imp->mesh.index != mesh.index || imp->mesh.generation != mesh.generation ||
                          imp->variant != variant))
    {
        gpuscene::removeInstance(imp->instance);
        imp->instance = gpuscene::InstanceId();
    }
    imp->mesh = mesh;
    imp->variant = variant;
    if (!imp->instance || !gpuscene::alive(imp->instance))
    {
        static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        gpuscene::InstanceDesc d;
        d.mesh = mesh;
        d.variant = variant;
        d.transform = identity;
        d.hidden = true;
        d.castsShadow = false;
        imp->instance = gpuscene::addInstance(d);
        if (!imp->instance)
        {
            logf("%s not baked: no instance of its mesh", imp->name.c_str());
            return;
        }
    }
    imp->seen = false;
    if (!imp->queued)
    {
        imp->queued = true;
        s.queue.push_back(id.index);
    }
}

void destroy(Id id)
{
    State& s = state();
    Impostor* const imp = impostorOf(id);
    if (!imp)
        return;
    gpuscene::removeInstance(imp->instance);
    material::destroy(imp->material);
    if (gfx::Device* const device = rendvk::device())
    {
        device->destroy(imp->albedo);
        device->destroy(imp->normal);
    }
    if (imp->albedo)
        s.totals.atlasBytes -= kAtlasBytes;
    imp->generation += 1;  // even: free
    imp->albedo = imp->normal = gfx::Texture();
    imp->material = material::Instance();
    imp->instance = gpuscene::InstanceId();
    imp->queued = imp->baked = false;
    s.queue.erase(std::remove(s.queue.begin(), s.queue.end(), id.index), s.queue.end());
    s.free.push_back(id.index);
    --s.live;
    s.totals.impostors = s.live;
}

void update(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = rendvk::device();
    if (!device || s.queue.empty())
        return;
    const auto start = std::chrono::steady_clock::now();
    uint32_t done = 0;
    std::vector<uint32_t> later;
    for (uint32_t index : s.queue)
    {
        Impostor& imp = s.impostors[index];
        if (!isAlive(imp) || !imp.queued)
            continue;
        if (!imp.seen || done >= kPerFrame || !gpuscene::alive(imp.instance))
        {
            // Its instance reaches the GPU with this frame's records; it is drawn from the next.
            imp.seen = gpuscene::alive(imp.instance);
            if (imp.seen || gpuscene::alive(imp.mesh))
                later.push_back(index);
            continue;
        }
        if (!bakeOne(cmd, *device, imp))
            logf("%s: its bake drew no part", imp.name.c_str());
        ++done;
        imp.queued = false;
        gpuscene::removeInstance(imp.instance);
        imp.instance = gpuscene::InstanceId();
    }
    s.queue.swap(later);
    s.totals.milliseconds += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = rendvk::device();
    if (device)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "impostormip";
        cd.name = "impostor mips";
        s.mips = device->createComputePipeline(cd);
    }
    material::PassDesc pass;
    pass.name = kBakePass;
    pass.colourCount = 2;
    pass.colourFormats[0] = gfx::Format::rgba8Unorm;
    pass.colourFormats[1] = gfx::Format::rgba8Unorm;
    pass.depthFormat = gfx::Format::d32Float;
    pass.depthCompare = gfx::CompareOp::greaterEqual;
    material::registerPass(pass);
    // Entries outlive a device's release; material::prepare remakes their pipelines.
    static bool added = false;
    if (added)
        return;
    added = true;
    material::PassEntry entry;
    entry.pass = scene::kMaterialPass;
    entry.module = "impostorscene";
    material::addEntry(model(), entry);
    // M6.7: without the local lights.
    entry.pass = scene::kUnlitPass;
    entry.fragmentEntry = "psMainUnlit";
    material::addEntry(model(), entry);
    entry.fragmentEntry = "psMain";
    // M6.5: the depth views, the views' coverage and depth without the shading.
    entry.pass = scene::kDepthViewPass;
    entry.fragmentEntry = "psDepth";
    material::addEntry(model(), entry);
    entry.fragmentEntry = "psMain";
    entry.pass = kBakePass;
    entry.vertexEntry = "vsDepth";  // no motion (M6.4)
    entry.fragmentEntry = "psBake";
    entry.module = "standardscene";
    material::addEntry(material::standard::model(), entry);
    entry.module = "foliagescene";
    material::addEntry(material::foliage::model(), entry);
}

void release()
{
    State& s = state();
    gfx::Device* const device = rendvk::device();
    for (Impostor& imp : s.impostors)
    {
        if (!isAlive(imp))
            continue;
        if (device)
        {
            device->destroy(imp.albedo);
            device->destroy(imp.normal);
        }
        imp.albedo = imp.normal = gfx::Texture();
        imp.baked = false;
        const gpu::ImpostorSurface b = block(imp);
        material::update(imp.material, &b, sizeof(b));
        // Baked again once the device is back.
        if (gpuscene::alive(imp.mesh))
            bake(Id{uint32_t(&imp - s.impostors.data()), imp.generation}, imp.mesh, imp.variant);
    }
    s.totals.atlasBytes = 0;
    mesh::release(s.quad);  // quad() makes it again with the next device
    if (device)
        device->destroy(s.depth);
    s.depth = gfx::Texture();
    s.mips = gfx::Pipeline();
    s.sampler = 0;
}

Stats stats()
{
    return state().totals;
}

} // namespace impostor
} // namespace rendvk
