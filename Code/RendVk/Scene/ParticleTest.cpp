// rend-rewrite M5.9: the particles' test scene; see ParticleTest.h.
#include "ParticleTest.h"

#include "../D3D9Off/Bridge.h"
#include "../GpuScene/GpuScene.h"
#include "../Material/Material.h"
#include "../Material/Standard.h"
#include "../Mesh/Mesh.h"
#include "../Particle/Particle.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rendvk {
namespace scene {
namespace particletest {

namespace {

constexpr float kForward = 14.0f;    // the row's distance ahead of the camera
constexpr float kSpacing = 3.0f;     // between columns
constexpr float kEyeHeight = 1.6f;   // the ground below the camera
constexpr float kReanchor = 60.0f;   // the camera's distance from the row that moves it
constexpr float kJump = 15.0f;       // a camera move in one frame that moves it (a spawn)
constexpr float kBlastPeriod = 3.0f; // the blast's instance is fired again this often, seconds

struct Vertex
{
    float position[3];
    float normal[3];
    float uv[2];
    float tangent[4];
};
static_assert(sizeof(Vertex) == 48, "Vertex is 48 bytes");

// A GPU-scene mesh of one part.
struct TestMesh
{
    mesh::Geometry geometry;
    material::Instance material;
    gpuscene::MeshId mesh;
};

enum Column
{
    kSmoke,
    kSparks,
    kTrail,
    kFrames,
    kRipples,
    kDust,
    kRain,
    kDebris,
    kNearSmoke,
    kBlast,      // M5.10's additions: fired again every kBlastPeriod seconds
    kGroundPuff,
    kGlow,
    kColumns
};

struct State
{
    bool on = false;
    bool made = false;
    float scale = 1.0f;
    gfx::Texture puff, ring, atlas;
    TestMesh cube, pane;
    gpuscene::InstanceId paneInstance;
    particle::EmitterId emitters[kColumns];
    particle::InstanceId instances[kColumns];
    bool anchored = false;
    float anchor[3] = {};
    float lastCamera[3] = {};
    float right[3] = {1.0f, 0.0f, 0.0f};
    float forward[3] = {0.0f, 0.0f, 1.0f};
    std::chrono::steady_clock::time_point start;
    float lastBlast = -1e9f;
    uint32_t blasts = 0;
};

State& state()
{
    static State s;
    return s;
}

// An RGBA8 texture of `size` texels from `texel(x, y)` (0..1 each), its sRGB view read as linear.
template <typename F>
gfx::Texture makeTexture(gfx::Device& device, uint32_t size, const char* name, F texel)
{
    std::vector<uint8_t> pixels(size_t(size) * size * 4);
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x)
        {
            float rgba[4];
            texel((float(x) + 0.5f) / float(size), (float(y) + 0.5f) / float(size), rgba);
            for (int c = 0; c < 4; ++c)
                pixels[(size_t(y) * size + x) * 4 + c] = uint8_t(std::fmin(std::fmax(rgba[c], 0.0f), 1.0f) * 255.0f + 0.5f);
        }
    gfx::TextureDesc td;
    td.format = gfx::Format::rgba8Unorm;
    td.width = td.height = size;
    td.name = name;
    const gfx::Texture t = device.createTexture(td);
    if (t)
        device.upload(t, 0, 0, pixels.data());
    return t;
}

float noise(float x, float y)
{
    // A few octaves of sines: enough texture for a puff.
    return 0.5f + 0.25f * std::sin(x * 13.1f + std::sin(y * 7.3f) * 2.0f) * std::sin(y * 11.7f + x * 3.1f) +
           0.125f * std::sin(x * 31.0f + y * 17.0f);
}

void makeTextures(gfx::Device& device, State& s)
{
    s.puff = makeTexture(device, 64, "particle test: puff", [](float u, float v, float* out) {
        const float dx = u * 2.0f - 1.0f, dy = v * 2.0f - 1.0f;
        const float d = std::sqrt(dx * dx + dy * dy);
        const float a = std::fmax(0.0f, 1.0f - d) * (0.6f + 0.8f * noise(u, v));
        out[0] = out[1] = out[2] = 0.85f + 0.15f * noise(v, u);
        out[3] = a;
    });
    s.ring = makeTexture(device, 64, "particle test: ring", [](float u, float v, float* out) {
        const float dx = u * 2.0f - 1.0f, dy = v * 2.0f - 1.0f;
        const float d = std::sqrt(dx * dx + dy * dy);
        out[0] = out[1] = out[2] = 1.0f;
        out[3] = std::fmax(0.0f, 1.0f - std::fabs(d - 0.8f) * 8.0f);
    });
    // Sixteen frames: a disc growing from frame to frame, its hue turning.
    s.atlas = makeTexture(device, 256, "particle test: atlas", [](float u, float v, float* out) {
        const int column = int(u * 4.0f), row = int(v * 4.0f);
        const int frame = row * 4 + column;
        const float cu = u * 4.0f - float(column), cv = v * 4.0f - float(row);
        const float dx = cu * 2.0f - 1.0f, dy = cv * 2.0f - 1.0f;
        const float radius = 0.25f + 0.045f * float(frame);
        const float d = std::sqrt(dx * dx + dy * dy);
        const float hue = float(frame) / 16.0f * 6.2831853f;
        out[0] = 0.5f + 0.5f * std::cos(hue);
        out[1] = 0.5f + 0.5f * std::cos(hue - 2.094f);
        out[2] = 0.5f + 0.5f * std::cos(hue + 2.094f);
        out[3] = std::fmin(1.0f, std::fmax(0.0f, (radius - d) * 12.0f));
    });
}

bool uploadMesh(TestMesh& m, const std::vector<Vertex>& vertices, const std::vector<uint16_t>& indices, const char* name,
                const float* boundsMin, const float* boundsMax)
{
    mesh::Geometry& g = m.geometry;
    mesh::Stream& stream = g.streams[0];
    stream.add(mesh::Usage::position, 0, gfx::VertexElement::float3, 0);
    stream.add(mesh::Usage::normal, 0, gfx::VertexElement::float3, 12);
    stream.add(mesh::Usage::texcoord, 0, gfx::VertexElement::float2, 24);
    stream.add(mesh::Usage::tangent, 0, gfx::VertexElement::float4, 32);
    uint64_t size = 0;
    mesh::place(stream, size, uint32_t(vertices.size()), sizeof(Vertex));
    g.vertices = mesh::upload(vertices.data(), size, name);
    g.indices = mesh::upload(indices.data(), indices.size() * 2, name);
    g.vertexCount = uint32_t(vertices.size());
    g.indexCount = uint32_t(indices.size());
    if (!g.vertices || !g.indices || !m.material)
        return false;  // logged where it failed
    gpuscene::Part part;
    part.indexCount = g.indexCount;
    part.material = m.material;
    gpuscene::Variant variant;
    variant.partCount = 1;
    std::memcpy(variant.boundsMin, boundsMin, sizeof(variant.boundsMin));
    std::memcpy(variant.boundsMax, boundsMax, sizeof(variant.boundsMax));
    gpuscene::MeshDesc md;
    md.geometry = &g;
    md.parts = &part;
    md.partCount = 1;
    md.variants = &variant;
    md.variantCount = 1;
    md.name = name;
    m.mesh = gpuscene::addMesh(md);
    return bool(m.mesh);
}

// A unit cube about the origin, a face per side.
void makeCube(TestMesh& m)
{
    material::standard::Desc d;
    d.name = "particle test: debris";
    const float colour[4] = {0.55f, 0.35f, 0.2f, 1.0f};
    std::memcpy(d.baseColourFactor, colour, sizeof(colour));
    d.roughness[0] = d.roughness[1] = 0.7f;
    m.material = material::standard::create(d);
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    for (int axis = 0; axis < 3; ++axis)
        for (int sign = -1; sign <= 1; sign += 2)
        {
            float n[3] = {0.0f, 0.0f, 0.0f};
            n[axis] = float(sign);
            const int ua = (axis + 1) % 3, va = (axis + 2) % 3;
            const uint16_t first = uint16_t(vertices.size());
            for (int corner = 0; corner < 4; ++corner)
            {
                const float cu = (corner & 1) ? 0.5f : -0.5f, cv = (corner & 2) ? 0.5f : -0.5f;
                Vertex v{};
                v.position[axis] = 0.5f * float(sign);
                v.position[ua] = cu;
                v.position[va] = cv;
                std::memcpy(v.normal, n, sizeof(n));
                v.uv[0] = cu + 0.5f;
                v.uv[1] = cv + 0.5f;
                v.tangent[ua] = 1.0f;
                v.tangent[3] = 1.0f;
                vertices.push_back(v);
            }
            // Wound so that its outside faces the normal, both signs.
            const uint16_t a = first, b = uint16_t(first + 1), c = uint16_t(first + 2), e = uint16_t(first + 3);
            if (sign > 0)
            {
                const uint16_t quad[6] = {a, c, b, b, c, e};
                indices.insert(indices.end(), quad, quad + 6);
            }
            else
            {
                const uint16_t quad[6] = {a, b, c, b, e, c};
                indices.insert(indices.end(), quad, quad + 6);
            }
        }
    const float lo[3] = {-0.5f, -0.5f, -0.5f}, hi[3] = {0.5f, 0.5f, 0.5f};
    uploadMesh(m, vertices, indices, "particle test: cube", lo, hi);
}

// A pane of glass, `width` by `height` metres across x and y, its bottom edge on the origin.
void makePane(TestMesh& m, float width, float height)
{
    material::standard::Desc d;
    d.name = "particle test: glass";
    const float colour[4] = {0.55f, 0.75f, 0.9f, 0.3f};
    std::memcpy(d.baseColourFactor, colour, sizeof(colour));
    d.roughness[0] = d.roughness[1] = 0.1f;
    d.state.alpha = material::AlphaMode::blended;
    d.state.twoSided = true;
    m.material = material::standard::create(d);
    std::vector<Vertex> vertices(4);
    for (int corner = 0; corner < 4; ++corner)
    {
        Vertex& v = vertices[corner];
        v.position[0] = ((corner & 1) ? 0.5f : -0.5f) * width;
        v.position[1] = (corner & 2) ? height : 0.0f;
        v.normal[2] = -1.0f;
        v.uv[0] = (corner & 1) ? 1.0f : 0.0f;
        v.uv[1] = (corner & 2) ? 0.0f : 1.0f;
        v.tangent[0] = 1.0f;
        v.tangent[3] = 1.0f;
    }
    const std::vector<uint16_t> indices = {0, 2, 1, 1, 2, 3};
    const float lo[3] = {-0.5f * width, 0.0f, -0.01f}, hi[3] = {0.5f * width, height, 0.01f};
    uploadMesh(m, vertices, indices, "particle test: glass", lo, hi);
}

void setCurve(particle::Curve& c, std::initializer_list<std::pair<float, float>> keys)
{
    c.count = 0;
    for (const auto& k : keys)
        if (c.count < particle::Curve::kMaxKeys)
        {
            c.age[c.count] = k.first;
            c.value[c.count] = k.second;
            ++c.count;
        }
}

void makeEmitters(State& s)
{
    const float k = s.scale;
    using particle::Desc;
    {
        Desc d;
        d.name = "test smoke";
        d.rate = 12.0f * k;
        d.shape = particle::Shape::sphere;
        d.extent[0] = d.extent[1] = d.extent[2] = 0.4f;
        d.coneAngle = 15.0f;
        d.speed[0] = 0.5f;
        d.speed[1] = 1.2f;
        d.lifetime[0] = 5.0f;
        d.lifetime[1] = 7.0f;
        d.size[0] = 0.8f;
        d.size[1] = 1.2f;
        d.rotation[1] = 360.0f;
        d.spin[0] = -20.0f;
        d.spin[1] = 20.0f;
        const float grey[4] = {0.45f, 0.45f, 0.47f, 1.0f};
        std::memcpy(d.colourA, grey, sizeof(grey));
        std::memcpy(d.colourB, grey, sizeof(grey));
        d.colourB[0] = d.colourB[1] = d.colourB[2] = 0.6f;
        d.gravity[1] = 0.3f;
        d.drag = 0.3f;
        d.wind = 1.0f;
        setCurve(d.sizeCurve, {{0.0f, 1.0f}, {1.0f, 4.0f}});
        setCurve(d.opacityCurve, {{0.0f, 0.0f}, {0.1f, 0.6f}, {0.6f, 0.4f}, {1.0f, 0.0f}});
        setCurve(d.spinCurve, {{0.0f, 1.0f}, {1.0f, 0.2f}});
        d.texture = s.puff;
        d.volume = 0.7f;
        d.softness = 0.6f;
        s.emitters[kSmoke] = particle::addEmitter(d);
        d.name = "test smoke (near)";
        d.rate = 6.0f * k;
        s.emitters[kNearSmoke] = particle::addEmitter(d);
    }
    {
        Desc d;
        d.name = "test sparks";
        d.bursts[0].count = uint32_t(60.0f * k);
        d.bursts[0].interval = 1.5f;
        d.bursts[0].repeats = -1;
        d.burstCount = 1;
        d.coneAngle = 35.0f;
        d.speed[0] = 6.0f;
        d.speed[1] = 9.0f;
        d.lifetime[0] = 2.0f;
        d.lifetime[1] = 3.0f;
        d.size[0] = 0.04f;
        d.size[1] = 0.07f;
        const float hot[4] = {1.0f, 0.6f, 0.2f, 1.0f};
        std::memcpy(d.colourA, hot, sizeof(hot));
        std::memcpy(d.colourB, hot, sizeof(hot));
        d.colourB[1] = 0.85f;
        d.gravity[1] = -9.81f;
        d.collision = particle::Collision::bounce;
        d.bounce = 0.4f;
        d.friction = 0.3f;
        d.radius = 0.5f;
        setCurve(d.opacityCurve, {{0.0f, 1.0f}, {0.7f, 1.0f}, {1.0f, 0.0f}});
        d.draw = particle::Draw::velocity;
        d.stretch = 0.03f;
        d.lit = 0.0f;
        d.emission = 60000.0f;
        d.additive = 1.0f;
        d.softness = 0.0f;
        s.emitters[kSparks] = particle::addEmitter(d);
    }
    {
        Desc d;
        d.name = "test trail";
        d.perMetre = 4.0f * k;
        d.lifetime[0] = d.lifetime[1] = 2.5f;
        d.size[0] = d.size[1] = 0.25f;
        const float light[4] = {0.8f, 0.8f, 0.8f, 1.0f};
        std::memcpy(d.colourA, light, sizeof(light));
        std::memcpy(d.colourB, light, sizeof(light));
        setCurve(d.sizeCurve, {{0.0f, 1.0f}, {1.0f, 2.4f}});
        setCurve(d.opacityCurve, {{0.0f, 0.8f}, {1.0f, 0.0f}});
        d.gravity[1] = 0.2f;
        d.draw = particle::Draw::ribbon;
        d.texture = s.puff;
        d.volume = 0.3f;
        s.emitters[kTrail] = particle::addEmitter(d);
    }
    {
        Desc d;
        d.name = "test frames";
        d.rate = 3.0f * k;
        d.speed[0] = d.speed[1] = 0.3f;
        d.lifetime[0] = d.lifetime[1] = 4.0f;
        d.size[0] = d.size[1] = 1.2f;
        particle::ColourCurve& c = d.colourCurve;
        c.count = 3;
        c.age[0] = 0.0f;
        c.age[1] = 0.5f;
        c.age[2] = 1.0f;
        const float keys[3][3] = {{1.0f, 1.0f, 1.0f}, {1.0f, 0.3f, 0.3f}, {0.3f, 0.3f, 1.0f}};
        std::memcpy(c.value, keys, sizeof(keys));
        setCurve(d.opacityCurve, {{0.0f, 0.0f}, {0.1f, 1.0f}, {0.9f, 1.0f}, {1.0f, 0.0f}});
        d.texture = s.atlas;
        d.frameColumns = d.frameRows = 4;
        d.frameCount = 16;
        d.framesOverLife = true;
        d.volume = 0.0f;
        s.emitters[kFrames] = particle::addEmitter(d);
    }
    {
        Desc d;
        d.name = "test ripples";
        d.rate = 4.0f * k;
        d.shape = particle::Shape::disc;
        d.extent[0] = 1.5f;
        d.lifetime[0] = d.lifetime[1] = 3.0f;
        d.size[0] = d.size[1] = 0.3f;
        d.rotation[1] = 360.0f;
        setCurve(d.sizeCurve, {{0.0f, 1.0f}, {1.0f, 8.0f}});
        setCurve(d.opacityCurve, {{0.0f, 0.8f}, {1.0f, 0.0f}});
        d.holdToPlane = true;
        d.draw = particle::Draw::oriented;
        d.texture = s.ring;
        d.volume = 0.0f;
        d.softness = 0.0f;
        s.emitters[kRipples] = particle::addEmitter(d);
    }
    {
        Desc d;
        d.name = "test dust";
        d.rate = 20.0f * k;
        d.shape = particle::Shape::sphere;
        d.extent[0] = d.extent[1] = d.extent[2] = 0.3f;
        d.coneAngle = 180.0f;
        d.speed[0] = 0.1f;
        d.speed[1] = 0.4f;
        d.lifetime[0] = 3.0f;
        d.lifetime[1] = 5.0f;
        d.size[0] = 0.1f;
        d.size[1] = 0.2f;
        const float sand[4] = {0.7f, 0.62f, 0.5f, 0.8f};
        std::memcpy(d.colourA, sand, sizeof(sand));
        std::memcpy(d.colourB, sand, sizeof(sand));
        d.drag = 1.5f;
        d.wind = 1.0f;
        setCurve(d.opacityCurve, {{0.0f, 0.0f}, {0.2f, 1.0f}, {1.0f, 0.0f}});
        s.emitters[kDust] = particle::addEmitter(d);
    }
    {
        Desc d;
        d.name = "test rain onto a plane";
        d.rate = 25.0f * k;
        d.shape = particle::Shape::disc;
        d.extent[0] = 0.8f;
        d.direction[1] = -1.0f;
        d.lifetime[0] = d.lifetime[1] = 3.0f;
        d.size[0] = d.size[1] = 0.08f;
        const float water[4] = {0.6f, 0.7f, 0.9f, 0.9f};
        std::memcpy(d.colourA, water, sizeof(water));
        std::memcpy(d.colourB, water, sizeof(water));
        d.gravity[1] = -9.81f;
        d.collision = particle::Collision::die;
        d.collideDepth = false;
        d.draw = particle::Draw::velocity;
        d.stretch = 0.02f;
        s.emitters[kRain] = particle::addEmitter(d);
    }
    if (s.cube.mesh)
    {
        Desc d;
        d.name = "test debris";
        d.bursts[0].count = uint32_t(30.0f * k);
        d.bursts[0].interval = 1.0f;
        d.bursts[0].repeats = -1;
        d.burstCount = 1;
        d.coneAngle = 30.0f;
        d.speed[0] = 4.0f;
        d.speed[1] = 6.0f;
        d.lifetime[0] = 3.0f;
        d.lifetime[1] = 4.0f;
        d.size[0] = 0.1f;
        d.size[1] = 0.2f;
        d.spin[0] = 180.0f;
        d.spin[1] = 360.0f;
        d.rotation[1] = 360.0f;
        d.gravity[1] = -9.81f;
        d.collision = particle::Collision::bounce;
        d.bounce = 0.3f;
        d.friction = 0.5f;
        d.radius = 0.5f;
        setCurve(d.opacityCurve, {{0.0f, 1.0f}, {0.7f, 1.0f}, {1.0f, 0.0f}});
        setCurve(d.spinCurve, {{0.0f, 1.0f}, {1.0f, 0.3f}});
        d.draw = particle::Draw::mesh;
        d.mesh = s.cube.mesh;
        d.meshRadius = 0.87f;
        s.emitters[kDebris] = particle::addEmitter(d);
    }
    {
        // A ring blast: a prewarmed burst out of a 270° ring band, slowed by quadratic drag, its speed
        // falling over its short duration, fired again at a quarter of the clock's rate.
        Desc d;
        d.name = "test blast";
        d.rate = 400.0f * k;
        d.duration = 0.3f;
        d.prewarm = 0.15f;
        d.shape = particle::Shape::disc;
        d.extent[0] = 1.2f;
        d.extent[1] = 0.1f;
        d.innerRadius = 1.0f;
        d.arc = 270.0f;
        d.outward = true;
        d.coneAngle = 10.0f;
        d.speed[0] = 18.0f;
        d.speed[1] = 24.0f;
        setCurve(d.speedOverDuration, {{0.0f, 1.0f}, {1.0f, 0.2f}});
        d.lifetime[0] = 1.5f;
        d.lifetime[1] = 2.0f;
        d.size[0] = 0.3f;
        d.size[1] = 0.5f;
        d.rotation[1] = 360.0f;
        const float dust[4] = {0.55f, 0.5f, 0.42f, 1.0f};
        std::memcpy(d.colourA, dust, sizeof(dust));
        std::memcpy(d.colourB, dust, sizeof(dust));
        d.quadraticDrag = 0.3f;
        d.gravity[1] = -1.0f;
        setCurve(d.sizeCurve, {{0.0f, 1.0f}, {1.0f, 3.0f}});
        setCurve(d.opacityCurve, {{0.0f, 0.9f}, {1.0f, 0.0f}});
        d.texture = s.puff;
        d.volume = 0.6f;
        s.emitters[kBlast] = particle::addEmitter(d);
    }
    {
        // Puffs that grow up from the ground: the pivot on their bottom edge.
        Desc d;
        d.name = "test ground puff";
        d.rate = 3.0f * k;
        d.shape = particle::Shape::sphere;
        d.extent[0] = 0.6f;
        d.extent[1] = 0.0f;
        d.extent[2] = 0.3f;
        d.lifetime[0] = d.lifetime[1] = 3.0f;
        d.size[0] = d.size[1] = 0.6f;
        setCurve(d.sizeCurve, {{0.0f, 0.5f}, {1.0f, 2.5f}});
        setCurve(d.opacityCurve, {{0.0f, 0.0f}, {0.2f, 0.8f}, {1.0f, 0.0f}});
        const float grey[4] = {0.5f, 0.5f, 0.5f, 1.0f};
        std::memcpy(d.colourA, grey, sizeof(grey));
        std::memcpy(d.colourB, grey, sizeof(grey));
        d.pivot[1] = -0.5f;
        d.texture = s.puff;
        d.softness = 0.2f;
        s.emitters[kGroundPuff] = particle::addEmitter(d);
    }
    {
        Desc d;
        d.name = "test first-person glow";
        d.rate = 15.0f * k;
        d.shape = particle::Shape::sphere;
        d.extent[0] = d.extent[1] = d.extent[2] = 0.02f;
        d.direction[1] = 0.0f;
        d.direction[2] = 1.0f;
        d.coneAngle = 20.0f;
        d.speed[0] = 0.2f;
        d.speed[1] = 0.4f;
        d.lifetime[0] = 0.4f;
        d.lifetime[1] = 0.7f;
        d.size[0] = 0.04f;
        d.size[1] = 0.06f;
        setCurve(d.sizeCurve, {{0.0f, 1.0f}, {1.0f, 3.0f}});
        setCurve(d.opacityCurve, {{0.0f, 1.0f}, {1.0f, 0.0f}});
        const float glow[4] = {1.0f, 0.55f, 0.15f, 1.0f};
        std::memcpy(d.colourA, glow, sizeof(glow));
        std::memcpy(d.colourB, glow, sizeof(glow));
        d.localSpace = true;
        d.lit = 0.0f;
        d.emission = 20000.0f;
        d.additive = 1.0f;
        d.softness = 0.0f;
        s.emitters[kGlow] = particle::addEmitter(d);
    }
}

// The transform of a column at `x` along the row and `height` above the ground, `ahead` metres closer
// or further than the row, upright.
void place(const State& s, float x, float height, float ahead, float out[16])
{
    const float identity[16] = {s.right[0], 0.0f, s.right[2], 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                                s.forward[0], 0.0f, s.forward[2], 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    std::memcpy(out, identity, sizeof(identity));
    for (int i = 0; i < 3; ++i)
        out[12 + i] = s.anchor[i] + s.right[i] * x + s.forward[i] * ahead;
    out[13] += height;
}

void makeInstances(State& s, const View& view)
{
    // The row's frame: the camera's heading, level.
    const float* m = view.worldToView;
    float right[3] = {m[0], 0.0f, m[8]};
    const float length = std::sqrt(right[0] * right[0] + right[2] * right[2]);
    if (length <= 0.0f)
        return;
    s.right[0] = right[0] / length;
    s.right[1] = 0.0f;
    s.right[2] = right[2] / length;
    s.forward[0] = -s.right[2];
    s.forward[1] = 0.0f;
    s.forward[2] = s.right[0];
    for (int i = 0; i < 3; ++i)
        s.anchor[i] = view.position[i] + s.forward[i] * kForward;
    s.anchor[1] = view.position[1] - kEyeHeight;
    s.anchored = true;

    for (particle::InstanceId& i : s.instances)
    {
        particle::remove(i);
        i = particle::InstanceId();
    }
    const float ground = s.anchor[1];
    const struct
    {
        Column column;
        float x;
        float height;
        float ahead;
    } columns[] = {{kSmoke, -12.0f, 0.3f, 0.0f},  {kSparks, -9.0f, 0.2f, 0.0f}, {kTrail, -6.0f, 1.5f, 0.0f},
                   {kFrames, -3.0f, 1.2f, 0.0f},  {kRipples, 0.0f, 0.0f, 0.0f}, {kDust, 3.0f, 1.0f, 0.0f},
                   {kRain, 6.0f, 4.0f, 0.0f},     {kDebris, 9.0f, 0.3f, 0.0f},  {kNearSmoke, -7.5f, 0.3f, -6.0f},
                   {kGroundPuff, 4.5f, 0.0f, -7.0f}};
    for (const auto& c : columns)
    {
        if (!particle::alive(s.emitters[c.column]))
            continue;
        float t[16];
        place(s, c.x, c.height, c.ahead, t);
        particle::InstanceDesc id;
        id.emitter = s.emitters[c.column];
        id.transform = t;
        if (c.column == kRipples)
        {
            id.hasPlane = true;
            id.plane.offset = -(ground + 0.05f);
        }
        else if (c.column == kRain)
        {
            id.hasPlane = true;
            id.plane.offset = -(ground + 1.5f);
        }
        s.instances[c.column] = particle::addInstance(id);
    }
    if (particle::alive(s.emitters[kGlow]))
    {
        const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        particle::InstanceDesc id;
        id.emitter = s.emitters[kGlow];
        id.transform = identity;
        id.layer = particle::Layer::overlay;
        s.instances[kGlow] = particle::addInstance(id);
    }
    // The glass pane across the middle of the row, 4 m nearer than it.
    if (s.pane.mesh)
    {
        float t[16];
        place(s, -6.0f, 0.0f, -4.0f, t);
        if (!s.paneInstance)
        {
            gpuscene::InstanceDesc d;
            d.mesh = s.pane.mesh;
            d.transform = t;
            d.cull.radius = 6.0f;
            d.castsShadow = false;
            s.paneInstance = gpuscene::addInstance(d);
        }
        else
            gpuscene::setTransform(s.paneInstance, t);
    }
    std::fprintf(stderr, "[rend-vk] particle test: row placed at %.1f %.1f %.1f\n", s.anchor[0], s.anchor[1], s.anchor[2]);
    std::fflush(stderr);
}

void releaseMesh(TestMesh& m)
{
    gpuscene::removeMesh(m.mesh);
    mesh::release(m.geometry);
    material::destroy(m.material);
    m = TestMesh();
}

} // namespace

void prepare()
{
    State& s = state();
    const char* env = std::getenv("BF2_REND_VK_PARTICLE_TEST");
    if (s.on || !env || std::atof(env) <= 0.0)
        return;
    s.on = true;
    s.scale = static_cast<float>(std::atof(env));
    std::fprintf(stderr, "[rend-vk] particle test: on, spawns times %.2f (BF2_REND_VK_PARTICLE_TEST)\n", s.scale);
    std::fflush(stderr);
}

void update(const View& view)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.on || !device)
        return;
    if (!s.made)
    {
        s.made = true;
        makeTextures(*device, s);
        makeCube(s.cube);
        makePane(s.pane, 9.0f, 3.0f);
        makeEmitters(s);
        s.start = std::chrono::steady_clock::now();
    }
    const float dx = view.position[0] - s.anchor[0], dz = view.position[2] - s.anchor[2];
    float jump = 0.0f;
    for (int i = 0; i < 3; ++i)
        jump += (view.position[i] - s.lastCamera[i]) * (view.position[i] - s.lastCamera[i]);
    std::memcpy(s.lastCamera, view.position, sizeof(s.lastCamera));
    if (!s.anchored || dx * dx + dz * dz > kReanchor * kReanchor || jump > kJump * kJump)
        makeInstances(s, view);
    if (!s.anchored)
        return;
    const float time = std::chrono::duration<float>(std::chrono::steady_clock::now() - s.start).count();
    // The trail's instance goes round a circle of 2.5 m.
    if (particle::alive(s.instances[kTrail]))
    {
        float t[16];
        place(s, -6.0f + 2.5f * std::cos(time * 1.2f), 1.5f + 0.5f * std::sin(time * 0.7f), 2.5f * std::sin(time * 1.2f), t);
        particle::setTransform(s.instances[kTrail], t);
    }
    // The blast, fired again: the last one is released, the new one runs at a quarter of the clock's
    // rate every other time.
    if (particle::alive(s.emitters[kBlast]) && time - s.lastBlast >= kBlastPeriod)
    {
        s.lastBlast = time;
        particle::release(s.instances[kBlast]);
        float t[16];
        place(s, -1.5f, 0.5f, -7.0f, t);
        particle::InstanceDesc id;
        id.emitter = s.emitters[kBlast];
        id.transform = t;
        id.timeScale = (s.blasts++ & 1) ? 0.25f : 1.0f;
        s.instances[kBlast] = particle::addInstance(id);
    }
    // The glow in the camera's space: 0.6 m ahead, 0.25 m right and 0.15 m below the eye.
    if (particle::alive(s.instances[kGlow]))
    {
        const float* m = view.worldToView;
        const float right[3] = {m[0], m[4], m[8]}, up[3] = {m[1], m[5], m[9]}, forward[3] = {m[2], m[6], m[10]};
        float t[16] = {right[0], right[1], right[2], 0.0f, up[0], up[1], up[2], 0.0f,
                       forward[0], forward[1], forward[2], 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        for (int i = 0; i < 3; ++i)
            t[12 + i] = view.position[i] + forward[i] * 0.6f + right[i] * 0.25f - up[i] * 0.15f;
        particle::setTransform(s.instances[kGlow], t);
    }
}

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    for (particle::InstanceId& i : s.instances)
        particle::remove(i);
    for (particle::EmitterId& e : s.emitters)
        particle::removeEmitter(e);
    gpuscene::removeInstance(s.paneInstance);
    releaseMesh(s.cube);
    releaseMesh(s.pane);
    if (device)
    {
        device->destroy(s.puff);
        device->destroy(s.ring);
        device->destroy(s.atlas);
    }
    const bool on = s.on;
    const float scale = s.scale;
    s = State();
    s.on = on;
    s.scale = scale;
}

} // namespace particletest
} // namespace scene
} // namespace rendvk
