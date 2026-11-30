// rend-rewrite M3.4, M5.4: the material spheres and the test plants; see Spheres.h.
#include "Spheres.h"

#include "../D3D9Off/Bridge.h"
#include "../GpuScene/GpuScene.h"
#include "../Material/Foliage.h"
#include "../Material/Material.h"
#include "../Material/Standard.h"
#include "../Mesh/Mesh.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rendvk {
namespace scene {
namespace spheres {

namespace {

constexpr int kColumns = 6;
constexpr int kRows = 2;
constexpr uint32_t kVertices = 48 * 24 * 6;  // spheres.slang, kSegments * kRings * 6

// Shaders/spheres.slang, Push and Sphere.
struct Push
{
    uint32_t frameBuffer, frameOffset, materialBuffer, tableBuffer, tableOffset, pad[3];
};
struct Sphere
{
    float centre[4];
    uint32_t material[4];
};
static_assert(sizeof(Sphere) == 32, "Sphere matches spheres.slang");

// The test plant (M5.4): three crossed cards of kCardWidth by kCardHeight metres, kCardRows by
// kCardColumns quads each, standing on the instance's origin.
constexpr int kCards = 3;
constexpr int kCardRows = 4;
constexpr int kCardColumns = 2;
constexpr float kCardWidth = 1.2f;
constexpr float kCardHeight = 1.6f;
constexpr uint32_t kLeafSize = 128;
constexpr uint32_t kLeafMips = 8;

// The plant's vertex: position, normal, texture coordinates, tangent (w the bitangent's sign) and
// the foliage attribute (bend, flutter, occlusion).
struct PlantVertex
{
    float position[3];
    float normal[3];
    float uv[2];
    float tangent[4];
    float foliage[4];
};
static_assert(sizeof(PlantVertex) == 64, "PlantVertex is 64 bytes");

struct Plant
{
    bool made = false;
    gfx::Texture leaves;
    material::Instance material;
    mesh::Geometry geometry;
    gpuscene::MeshId mesh;
    gpuscene::InstanceId instances[2];
};

struct State
{
    bool on = false;
    gfx::Pipeline pipeline;
    material::Instance instances[kRows][kColumns];
    Plant plant;
};

State& state()
{
    static State s;
    return s;
}

// The leaf texture: a stem up the middle and leaves along it, cut out by alpha (soft at the edges,
// so box-filtered mips lose coverage), in sRGB greens; every mip box-filtered from the one above.
gfx::Texture makeLeaves(gfx::Device& device)
{
    std::vector<std::vector<uint8_t>> mips(kLeafMips);
    std::vector<uint8_t>& top = mips[0];
    top.assign(kLeafSize * kLeafSize * 4, 0);
    for (uint32_t i = 0; i < kLeafSize * kLeafSize; ++i)
    {
        top[i * 4 + 0] = 70;  // transparent texels keep a leaf colour, so filtering does not darken edges
        top[i * 4 + 1] = 120;
        top[i * 4 + 2] = 40;
    }
    auto put = [&](float x, float y, float alpha, const uint8_t rgb[3]) {
        if (x < 0.0f || y < 0.0f || x >= float(kLeafSize) || y >= float(kLeafSize) || alpha <= 0.0f)
            return;
        uint8_t* t = &top[(uint32_t(y) * kLeafSize + uint32_t(x)) * 4];
        const uint8_t a = uint8_t(std::min(alpha, 1.0f) * 255.0f + 0.5f);
        if (a < t[3])
            return;
        std::memcpy(t, rgb, 3);
        t[3] = a;
    };
    const float centre = 0.5f * float(kLeafSize);
    const uint8_t stem[3] = {85, 95, 45};
    for (uint32_t y = 4; y < kLeafSize; ++y)
        for (int dx = -2; dx <= 2; ++dx)
            put(centre + float(dx), float(y), 1.0f - 0.3f * std::fabs(float(dx)), stem);
    // Leaves in pairs up the stem, smaller towards the top (v = 0 at the top of the texture).
    for (int i = 0; i < 7; ++i)
    {
        const float y = float(kLeafSize) * (0.88f - 0.12f * float(i));
        const float length = 34.0f - 3.0f * float(i), width = 11.0f - 0.8f * float(i);
        for (int side = -1; side <= 1; side += 2)
        {
            const float angle = (side < 0 ? 3.14159265f : 0.0f) + float(side) * -0.55f;
            const float ax = std::cos(angle), ay = std::sin(angle);
            const float bx = centre + ax * length * 0.5f, by = y + ay * length * 0.5f;
            const uint8_t shade[3] = {uint8_t(55 + 6 * i), uint8_t(115 + 5 * i), uint8_t(30 + 2 * i)};
            for (int py = int(by - length); py <= int(by + length); ++py)
                for (int px = int(bx - length); px <= int(bx + length); ++px)
                {
                    const float dx = float(px) + 0.5f - bx, dy = float(py) + 0.5f - by;
                    const float u = (dx * ax + dy * ay) / (0.5f * length), v = (-dx * ay + dy * ax) / (0.5f * width);
                    const float d = std::sqrt(u * u + v * v);
                    // Alpha 1 inside, falling to 0 over the outer fifth of the ellipse.
                    const float alpha = (1.0f - d) * 5.0f;
                    const uint8_t vein[3] = {uint8_t(shade[0] + 25), uint8_t(shade[1] + 20), shade[2]};
                    put(float(px), float(py), alpha, std::fabs(v) < 0.12f ? vein : shade);
                }
        }
    }
    for (uint32_t m = 1; m < kLeafMips; ++m)
    {
        const uint32_t w = kLeafSize >> m, pw = kLeafSize >> (m - 1);
        mips[m].resize(w * w * 4);
        for (uint32_t y = 0; y < w; ++y)
            for (uint32_t x = 0; x < w; ++x)
                for (uint32_t c = 0; c < 4; ++c)
                {
                    const auto& p = mips[m - 1];
                    const uint32_t sum = p[((2 * y) * pw + 2 * x) * 4 + c] + p[((2 * y) * pw + 2 * x + 1) * 4 + c] +
                                         p[((2 * y + 1) * pw + 2 * x) * 4 + c] + p[((2 * y + 1) * pw + 2 * x + 1) * 4 + c];
                    mips[m][(y * w + x) * 4 + c] = uint8_t((sum + 2) / 4);
                }
    }
    gfx::TextureDesc td;
    td.format = gfx::Format::rgba8Unorm;
    td.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::copySource;
    td.width = td.height = kLeafSize;
    td.mipLevels = kLeafMips;
    td.name = "test plant: leaves";
    const gfx::Texture t = device.createTexture(td);
    for (uint32_t m = 0; t && m < kLeafMips; ++m)
        device.upload(t, m, 0, mips[m].data());
    return t;
}

// The plant's mesh and material, and its two instances (placed by update).
void makePlant(gfx::Device& device, Plant& p)
{
    p.made = true;
    p.leaves = makeLeaves(device);
    material::foliage::Desc d;
    d.name = "test plant";
    d.baseColour = p.leaves;
    const float transmission[3] = {1.0f, 0.95f, 0.55f};
    std::memcpy(d.transmissionColour, transmission, sizeof(transmission));
    d.transmissionStrength = 0.45f;
    d.roughness[0] = d.roughness[1] = 0.55f;
    p.material = material::foliage::create(d);

    std::vector<PlantVertex> vertices;
    std::vector<uint16_t> indices;
    for (int card = 0; card < kCards; ++card)
    {
        const float angle = float(card) * 3.14159265f / float(kCards);
        const float ax = std::cos(angle), az = std::sin(angle);
        const uint16_t first = uint16_t(vertices.size());
        for (int row = 0; row <= kCardRows; ++row)
            for (int column = 0; column <= kCardColumns; ++column)
            {
                const float u = float(column) / float(kCardColumns), h = float(row) / float(kCardRows);
                const float across = (u - 0.5f) * kCardWidth;
                PlantVertex v{};
                v.position[0] = ax * across;
                v.position[1] = h * kCardHeight;
                v.position[2] = az * across;
                v.normal[0] = -az;
                v.normal[2] = ax;
                v.uv[0] = u;
                v.uv[1] = 1.0f - h;
                v.tangent[0] = ax;
                v.tangent[2] = az;
                v.tangent[3] = -1.0f;  // v grows downwards
                v.foliage[0] = 0.25f * h * h;  // bend, metres per unit of strength
                v.foliage[1] = 0.02f * h;      // flutter
                v.foliage[2] = 0.45f + 0.55f * h;
                vertices.push_back(v);
            }
        for (int row = 0; row < kCardRows; ++row)
            for (int column = 0; column < kCardColumns; ++column)
            {
                const uint16_t a = uint16_t(first + row * (kCardColumns + 1) + column);
                const uint16_t b = uint16_t(a + 1), c = uint16_t(a + kCardColumns + 1), e = uint16_t(c + 1);
                const uint16_t quad[6] = {a, c, b, b, c, e};
                indices.insert(indices.end(), quad, quad + 6);
            }
    }
    mesh::Geometry& g = p.geometry;
    mesh::Stream& stream = g.streams[0];
    stream.add(mesh::Usage::position, 0, gfx::VertexElement::float3, 0);
    stream.add(mesh::Usage::normal, 0, gfx::VertexElement::float3, 12);
    stream.add(mesh::Usage::texcoord, 0, gfx::VertexElement::float2, 24);
    stream.add(mesh::Usage::tangent, 0, gfx::VertexElement::float4, 32);
    stream.add(mesh::Usage::foliage, 0, gfx::VertexElement::float4, 48);
    uint64_t size = 0;
    mesh::place(stream, size, uint32_t(vertices.size()), sizeof(PlantVertex));
    g.vertices = mesh::upload(vertices.data(), size, "test plant");
    g.indices = mesh::upload(indices.data(), indices.size() * 2, "test plant");
    g.vertexCount = uint32_t(vertices.size());
    g.indexCount = uint32_t(indices.size());
    if (!g.vertices || !g.indices || !p.material)
        return;  // logged where it failed

    gpuscene::Part part;
    part.indexCount = g.indexCount;
    part.material = p.material;
    gpuscene::Variant variant;
    variant.partCount = 1;
    const float half = 0.5f * kCardWidth;
    const float boundsMin[3] = {-half, 0.0f, -half}, boundsMax[3] = {half, kCardHeight, half};
    std::memcpy(variant.boundsMin, boundsMin, sizeof(boundsMin));
    std::memcpy(variant.boundsMax, boundsMax, sizeof(boundsMax));
    gpuscene::MeshDesc md;
    md.geometry = &g;
    md.parts = &part;
    md.partCount = 1;
    md.variants = &variant;
    md.variantCount = 1;
    md.name = "test plant";
    p.mesh = gpuscene::addMesh(md);
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (gpuscene::InstanceId& i : p.instances)
    {
        gpuscene::InstanceDesc id;
        id.mesh = p.mesh;
        id.transform = identity;
        id.cull.radius = kCardHeight;
        id.castsShadow = false;
        i = gpuscene::addInstance(id);
    }
    std::fprintf(stderr, "[rend-vk] scene: test plants %s (BF2_REND_VK_SPHERES)\n",
                 p.mesh && p.instances[0] && p.instances[1] ? "on" : "could not be made");
    std::fflush(stderr);
}

void releasePlant(Plant& p)
{
    gfx::Device* const device = bridge::device();
    gpuscene::removeMesh(p.mesh);
    mesh::release(p.geometry);
    material::destroy(p.material);
    if (device)
        device->destroy(p.leaves);
    p = Plant();
}

} // namespace

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const char* env = std::getenv("BF2_REND_VK_SPHERES");
    if (s.on || !device || !env || std::atoi(env) == 0)
        return;
    gfx::PipelineDesc pd;
    pd.name = "material spheres";
    pd.module = "spheres";
    pd.colourCount = 1;
    pd.colourFormats[0] = kColourFormat;
    pd.depthFormat = kDepthFormat;
    pd.depthStencil.depthTest = true;
    pd.depthStencil.depthWrite = true;
    pd.depthStencil.depthCompare = kDepthCompare;
    s.pipeline = device->createPipeline(pd);
    // Linear base colours: a white dielectric (sRGB 0.8) and gold.
    const float colours[kRows][3] = {{0.604f, 0.604f, 0.604f}, {1.0f, 0.766f, 0.336f}};
    for (int row = 0; row < kRows; ++row)
        for (int column = 0; column < kColumns; ++column)
        {
            material::standard::Desc d;
            d.name = "material sphere";
            std::memcpy(d.baseColourFactor, colours[row], sizeof(colours[row]));
            d.roughness[0] = d.roughness[1] = float(column) / float(kColumns - 1);
            d.metalness = row == 1 ? 1.0f : 0.0f;
            s.instances[row][column] = material::standard::create(d);
        }
    s.on = static_cast<bool>(s.pipeline);
    std::fprintf(stderr, "[rend-vk] scene: material spheres %s (BF2_REND_VK_SPHERES)\n", s.on ? "on" : "could not be made");
    std::fflush(stderr);
}

void update(const View& view)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.on || !device)
        return;
    Plant& p = s.plant;
    if (!p.made)
        makePlant(*device, p);
    // Upright, turned with the camera about the vertical, either side of the spheres and below
    // them.
    const float* m = view.worldToView;
    float right[3] = {m[0], 0.0f, m[8]};
    const float length = std::sqrt(right[0] * right[0] + right[2] * right[2]);
    if (length <= 0.0f)
        return;
    right[0] /= length;
    right[2] /= length;
    const float forward[3] = {-right[2], 0.0f, right[0]};
    const float viewForward[3] = {m[2], m[6], m[10]};
    for (int side = 0; side < 2; ++side)
    {
        const float x = side == 0 ? -3.4f : 3.4f;
        float transform[16] = {right[0], 0.0f, right[2], 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                               forward[0], 0.0f, forward[2], 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        for (int i = 0; i < 3; ++i)
            transform[12 + i] = view.position[i] + viewForward[i] * 5.0f + right[i] * x;
        transform[13] -= 1.0f;
        gpuscene::setTransform(p.instances[side], transform);
    }
}

void draw(gfx::CommandList& cmd, const View& view, FrameRef frame)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.on || !device)
        return;
    const gfx::TransientAllocation table = device->transient(sizeof(Sphere) * kRows * kColumns, 256);
    if (!table)
        return;
    // The camera's axes in world space: the columns of the world-to-view rotation.
    const float* m = view.worldToView;
    const float right[3] = {m[0], m[4], m[8]};
    const float up[3] = {m[1], m[5], m[9]};
    const float forward[3] = {m[2], m[6], m[10]};
    Sphere* spheres = static_cast<Sphere*>(table.data);
    for (int row = 0; row < kRows; ++row)
        for (int column = 0; column < kColumns; ++column)
        {
            Sphere& sp = spheres[row * kColumns + column];
            const float x = (float(column) - 0.5f * float(kColumns - 1)) * 0.9f;
            const float y = row == 0 ? 0.45f : -0.45f;
            for (int i = 0; i < 3; ++i)
                sp.centre[i] = view.position[i] + forward[i] * 5.0f + right[i] * x + up[i] * y;
            sp.centre[3] = 0.4f;
            sp.material[0] = material::address(s.instances[row][column]);
            sp.material[1] = sp.material[2] = sp.material[3] = 0;
        }
    const Push push{frame.buffer, frame.offset, material::buffer(), device->descriptor(table.buffer),
                    static_cast<uint32_t>(table.offset), {0, 0, 0}};
    cmd.setPipeline(s.pipeline);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(kVertices, kRows * kColumns);
}

void release()
{
    State& s = state();
    for (auto& row : s.instances)
        for (material::Instance& i : row)
            material::destroy(i);
    releasePlant(s.plant);
    s = State();
}

} // namespace spheres
} // namespace scene
} // namespace rendvk
