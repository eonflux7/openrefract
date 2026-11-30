// rend-rewrite M3.10, M4.3: the terrain surface's start-up check; see Check.h.
// Shaders/terrainsurfacecheck.slang.
//
// Four terrain-surface cases, one pixel column each, with 1x1 textures so every texture and map
// reads one known texel wherever it is sampled:
//   0. a level point near the camera: two layers (one with a normal map, one triplanar with its
//      own side colour), their weights' remainder, the macro colour, both variation terms at
//      their near strength, and the baked map's shadow and occlusion channels;
//   1. a steep point halfway through the fade: the triplanar planes, the side colour and the side
//      channel of the variation term, the normal map's frame on a slope, and the layers' far
//      values (the first its texture's mean, the second fixed);
//   2. a point past the fade with no macro colour and no strength map: the ground is the layers'
//      far colours;
//   3. a layer in the weights' second slice, a layer that reads no slice, weights summing to more
//      than 1, and no baked map.
// The expected values are the formulas of Material/TerrainSurface.h evaluated here, as
// Shaders/terrainsurface.slang evaluates them.
#include "Check.h"

#include "Material.h"
#include "TerrainSurface.h"

#include "../D3D9Off/Bridge.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rendvk {
namespace material {

namespace {

namespace mt = terrain;

constexpr uint32_t kCases = 4;
constexpr uint32_t kTargets = 3;
constexpr const char* kPass = "material check";

// Shaders/terrainsurfacecheck.slang, Push.
struct Push
{
    uint32_t header[4];
    float position[4];
    float normal[4];
};
static_assert(sizeof(Push) <= 128, "the check's push constants fit");

struct V3
{
    float x, y, z;
};

V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 normalise(V3 v) { return v * (1.0f / std::sqrt(dot(v, v))); }
V3 lerp(V3 a, V3 b, float t) { return a + (b - a) * t; }
float lerp(float a, float b, float t) { return a + (b - a) * t; }
float saturate(float v) { return std::fmin(1.0f, std::fmax(0.0f, v)); }

float srgbToLinear(uint8_t v)
{
    const float c = v / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float halfToFloat(uint16_t h)
{
    const uint32_t sign = (h >> 15) & 1u, exponent = (h >> 10) & 0x1Fu, mantissa = h & 0x3FFu;
    float v;
    if (exponent == 0)
        v = std::ldexp(float(mantissa), -24);
    else if (exponent == 31)
        v = mantissa ? NAN : INFINITY;
    else
        v = std::ldexp(float(mantissa | 0x400u), int(exponent) - 25);
    return sign ? -v : v;
}

// A 1x1 texture and its texel, RGBA bytes.
struct Tex
{
    gfx::Texture texture;
    uint8_t texel[4] = {0, 0, 0, 0};

    float unorm(int c) const { return texel[c] / 255.0f; }
    V3 colour() const { return {srgbToLinear(texel[0]), srgbToLinear(texel[1]), srgbToLinear(texel[2])}; }
};

// Shaders/material.slang, decodeNormal.
V3 decodeNormal(const Tex& t, float scale)
{
    const float x = t.unorm(0) * 2.0f - 1.0f;
    const float y = t.unorm(1) * 2.0f - 1.0f;
    const float z = std::sqrt(saturate(1.0f - x * x - y * y));
    return normalise({x * scale, y * scale, z});
}

// Shaders/terrainsurface.slang, perpendicular and planeNormal.
V3 perpendicular(V3 v, V3 n, V3 fallback)
{
    const V3 p = v - n * dot(n, v);
    const float l = dot(p, p);
    return l > 1e-8f ? p * (1.0f / std::sqrt(l)) : fallback;
}

V3 planeNormal(const Tex& texel, float scale, V3 n, V3 u, V3 v)
{
    const V3 t = perpendicular(u, n, perpendicular(cross(v, n), n, {1.0f, 0.0f, 0.0f}));
    const V3 b = perpendicular(v - t * dot(t, v), n, cross(n, t));
    const V3 d = decodeNormal(texel, scale);
    return normalise(t * d.x + b * d.y + n * d.z);
}

V3 planeWeights(V3 n, const float thresholds[3])
{
    const V3 b{std::fmax(std::fabs(n.x) - thresholds[0], 0.0f), std::fmax(std::fabs(n.y) - thresholds[1], 0.0f),
               std::fmax(std::fabs(n.z) - thresholds[2], 0.0f)};
    const float total = b.x + b.y + b.z;
    return total > 0.0f ? b * (1.0f / total) : V3{0.0f, 1.0f, 0.0f};
}

// A 1x1 weights array: a texel per slice.
struct Weights
{
    gfx::Texture texture;
    uint8_t texel[2][4] = {};

    float unorm(uint32_t slice, int c) const { return slice < 2 ? texel[slice][c] / 255.0f : 0.0f; }
};

// The textures a case names, with their texels; null entries are absent.
struct CaseTextures
{
    const Tex* layerColour[mt::kLayers] = {};
    const Tex* layerSideColour[mt::kLayers] = {};
    const Tex* layerNormal[mt::kLayers] = {};
    const Tex* variation[mt::kVariations] = {};
    const Tex* macro = nullptr;
    const Weights* weights = nullptr;
    const Tex* strength = nullptr;
    const Tex* baked = nullptr;
};

struct Case
{
    mt::Desc desc;
    CaseTextures tex;
    V3 position{0.0f, 0.0f, 0.0f};
    V3 normal{0.0f, 1.0f, 0.0f};
    float distance = 0.0f;
};

// Expected colour, normal and roughness of a case.
void expected(const Case& c, float out[kTargets][4])
{
    const mt::Desc& d = c.desc;
    const V3 n = c.normal;
    const V3 w = planeWeights(n, d.triplanarThresholds);
    const float span = d.fadeEnd - d.fadeStart;
    const float fade = span > 0.0f ? saturate((c.distance - d.fadeStart) / span) : (c.distance < d.fadeStart ? 0.0f : 1.0f);

    V3 detail{1.0f, 1.0f, 1.0f};
    float roughness = d.farRoughness;
    V3 normal = n;
    if (d.layerCount != 0 && c.tex.weights)
    {
        V3 colourSum{0.0f, 0.0f, 0.0f};
        V3 normalSum{0.0f, 0.0f, 0.0f};
        float roughnessSum = 0.0f;
        float total = 0.0f;
        for (uint32_t i = 0; i < d.layerCount; ++i)
        {
            const mt::Layer& l = d.layers[i];
            const float weight = c.tex.weights->unorm(l.weightSlice, l.weightChannel);
            if (weight <= 0.0f)
                continue;
            const V3 factor{l.colourFactor[0], l.colourFactor[1], l.colourFactor[2]};
            const Tex* const top = c.tex.layerColour[i];
            V3 far{l.farColour[0], l.farColour[1], l.farColour[2]};
            if (l.farColourFromMean)
                far = top ? V3{factor.x * top->colour().x, factor.y * top->colour().y, factor.z * top->colour().z} : factor;
            const float farRoughness = l.farRoughness < 0.0f ? l.roughness : l.farRoughness;
            V3 colour = far;
            float layerRoughness = farRoughness;
            V3 layerNormal = n;
            if (fade < 1.0f)
            {
                const bool tri = l.mapping.projection == mt::Projection::triplanar;
                V3 near = factor;
                if (top)
                {
                    const Tex* const side = c.tex.layerSideColour[i] ? c.tex.layerSideColour[i] : top;
                    const V3 p = tri ? side->colour() * (w.x + w.z) + top->colour() * w.y : top->colour();
                    near = {near.x * p.x, near.y * p.y, near.z * p.z};
                }
                colour = lerp(near, far, fade);
                layerRoughness = lerp(l.roughness, farRoughness, fade);
                if (const Tex* const nm = c.tex.layerNormal[i])
                {
                    const float st = l.mapping.topScale < 0.0f ? -1.0f : 1.0f;
                    const float su = l.mapping.sideScale[0] < 0.0f ? -1.0f : 1.0f;
                    const float sv = l.mapping.sideScale[1] < 0.0f ? -1.0f : 1.0f;
                    const V3 y = planeNormal(*nm, l.normalScale, n, {st, 0.0f, 0.0f}, {0.0f, 0.0f, st});
                    layerNormal = y;
                    if (tri)
                    {
                        const V3 x = planeNormal(*nm, l.normalScale, n, {0.0f, 0.0f, su}, {0.0f, sv, 0.0f});
                        const V3 z = planeNormal(*nm, l.normalScale, n, {su, 0.0f, 0.0f}, {0.0f, sv, 0.0f});
                        layerNormal = normalise(x * w.x + y * w.y + z * w.z);
                    }
                }
            }
            colourSum = colourSum + colour * weight;
            roughnessSum += weight * layerRoughness;
            normalSum = normalSum + layerNormal * weight;
            total += weight;
        }
        if (total > 1.0f)
        {
            colourSum = colourSum * (1.0f / total);
            roughnessSum /= total;
            normalSum = normalSum * (1.0f / total);
        }
        const float rest = saturate(1.0f - total);
        detail = colourSum + V3{rest, rest, rest};
        roughness = roughnessSum + rest * d.farRoughness;
        const V3 blended = normalSum + n * rest;
        normal = normalise(lerp(dot(blended, blended) > 0.0f ? normalise(blended) : n, n, fade));
    }

    V3 colour = c.tex.macro ? c.tex.macro->colour() : V3{1.0f, 1.0f, 1.0f};
    colour = {colour.x * detail.x, colour.y * detail.y, colour.z * detail.z};
    for (int v = 0; v < mt::kVariations; ++v)
    {
        const mt::Variation& in = d.variations[v];
        const Tex* const t = c.tex.variation[v];
        if (!t)
            continue;
        float value = t->unorm(in.topChannel);
        if (in.mapping.projection == mt::Projection::triplanar)
            value = t->unorm(in.sideChannel) * (w.x + w.z) + value * w.y;
        const float strength = c.tex.strength ? c.tex.strength->unorm(in.strengthChannel) : 1.0f;
        const float s = strength * lerp(in.nearStrength, 1.0f, fade);
        colour = colour * std::pow(std::fmax(lerp(1.0f, 2.0f * value, s), 0.0f), in.contrast);
    }

    const Tex* const baked = c.tex.baked;
    const float occlusion = baked && d.occlusionChannel < 4 ? baked->unorm(d.occlusionChannel) : 1.0f;
    const float shadow = baked && d.shadowChannel < 4 ? baked->unorm(d.shadowChannel) : 1.0f;
    const float result[kTargets][4] = {{colour.x, colour.y, colour.z, 1.0f},
                                       {normal.x, normal.y, normal.z, roughness},
                                       {0.0f, occlusion, 0.0f, shadow}};
    std::memcpy(out, result, sizeof(result));
}

Tex make(gfx::Device& device, uint8_t r, uint8_t g, uint8_t b, uint8_t a, const char* name)
{
    Tex t;
    t.texel[0] = r;
    t.texel[1] = g;
    t.texel[2] = b;
    t.texel[3] = a;
    gfx::TextureDesc td;
    td.format = gfx::Format::rgba8Unorm;
    td.width = 1;
    td.height = 1;
    td.name = name;
    t.texture = device.createTexture(td);
    if (t.texture)
        device.upload(t.texture, 0, 0, t.texel);
    return t;
}

Weights makeWeights(gfx::Device& device, const uint8_t (&texel)[2][4])
{
    Weights t;
    std::memcpy(t.texel, texel, sizeof(t.texel));
    gfx::TextureDesc td;
    td.format = gfx::Format::rgba8Unorm;
    td.width = 1;
    td.height = 1;
    td.layers = 2;
    td.array = true;
    td.name = "terrain check: weights";
    t.texture = device.createTexture(td);
    if (t.texture)
        for (uint32_t i = 0; i < 2; ++i)
            device.upload(t.texture, 0, i, t.texel[i]);
    return t;
}

// A map of a 1x1 texture somewhere in the world; it reads its texel everywhere.
mt::Map map(gfx::Texture texture)
{
    mt::Map m;
    m.texture = texture;
    m.originX = -40.0f;
    m.originZ = 25.0f;
    m.spacingX = 512.0f;
    m.spacingZ = 256.0f;
    return m;
}

} // namespace

void runTerrainCheck()
{
    gfx::Device* const device = bridge::device();
    if (!device)
        return;

    const Tex macro = make(*device, 200, 150, 100, 255, "terrain check: macro colour");
    const Tex colour0 = make(*device, 128, 128, 128, 255, "terrain check: layer 0 colour");
    const Tex normal0 = make(*device, 160, 96, 255, 255, "terrain check: layer 0 normal");
    const Tex colour1 = make(*device, 60, 200, 90, 255, "terrain check: layer 1 colour");
    const Tex side1 = make(*device, 220, 40, 40, 255, "terrain check: layer 1 side colour");
    // Layer 0 in slice 0 blue, layer 1 in slice 0 green; layer 2 (case 3) in slice 1 red.
    const uint8_t weightTexels[2][4] = {{0, 100, 80, 0}, {200, 0, 0, 0}};
    const Weights weights = makeWeights(*device, weightTexels);
    const Tex strength = make(*device, 255, 0, 128, 0, "terrain check: strength");
    const Tex variation = make(*device, 90, 170, 60, 255, "terrain check: variation");
    const Tex baked = make(*device, 30, 180, 220, 0, "terrain check: baked");  // shadow green, occlusion blue
    const Tex* const all[] = {&macro, &colour0, &normal0, &colour1, &side1, &strength, &variation, &baked};

    gfx::SamplerDesc nearest;
    nearest.magFilter = nearest.minFilter = gfx::Filter::nearest;
    nearest.mipFilter = gfx::MipFilter::none;

    // The shared description: two layers and two variation terms.
    mt::Desc base;
    base.layerSampler = nearest;
    base.mapSampler = nearest;
    base.macro = map(macro.texture);
    base.weights = map(weights.texture);
    base.weightSlices = 2;
    base.strength = map(strength.texture);
    base.baked = map(baked.texture);
    base.shadowChannel = 1;
    base.occlusionChannel = 2;
    base.layerCount = 2;
    base.fadeStart = 10.0f;
    base.fadeEnd = 30.0f;
    base.farRoughness = 0.7f;
    base.triplanarThresholds[0] = 0.2f;
    base.triplanarThresholds[1] = 0.5f;
    base.triplanarThresholds[2] = 0.2f;
    {
        mt::Layer& l = base.layers[0];
        l.colour = colour0.texture;
        l.normal = normal0.texture;
        l.colourFactor[0] = 2.0f;
        l.colourFactor[1] = 1.5f;
        l.colourFactor[2] = 1.0f;
        l.roughness = 0.3f;
        l.normalScale = 0.8f;
        l.weightSlice = 0;
        l.weightChannel = 2;
        l.mapping.topScale = 0.25f;
    }
    {
        mt::Layer& l = base.layers[1];
        l.colour = colour1.texture;
        l.sideColour = side1.texture;
        l.roughness = 0.9f;
        l.weightSlice = 0;
        l.weightChannel = 1;
        l.farColourFromMean = false;
        l.farColour[0] = 0.25f;
        l.farColour[1] = 0.5f;
        l.farColour[2] = 0.125f;
        l.farRoughness = 0.6f;
        l.mapping.projection = mt::Projection::triplanar;
        l.mapping.topScale = 0.5f;
        l.mapping.sideScale[0] = 0.5f;
        l.mapping.sideScale[1] = -0.1f;
    }
    {
        mt::Variation& v = base.variations[0];
        v.texture = variation.texture;
        v.topChannel = 2;
        v.strengthChannel = 0;
        v.nearStrength = 0.5f;
        v.contrast = 2.2f;
        mt::Variation& m = base.variations[1];
        m.texture = variation.texture;
        m.mapping.projection = mt::Projection::triplanar;
        m.topChannel = 0;
        m.sideChannel = 1;
        m.strengthChannel = 2;
        m.contrast = 1.5f;
    }
    CaseTextures baseTex;
    baseTex.layerColour[0] = &colour0;
    baseTex.layerNormal[0] = &normal0;
    baseTex.layerColour[1] = &colour1;
    baseTex.layerSideColour[1] = &side1;
    baseTex.variation[0] = baseTex.variation[1] = &variation;
    baseTex.macro = &macro;
    baseTex.weights = &weights;
    baseTex.strength = &strength;
    baseTex.baked = &baked;

    Case cases[kCases];
    for (Case& c : cases)
    {
        c.desc = base;
        c.tex = baseTex;
    }
    cases[0].desc.name = "terrain check 0";
    cases[0].position = {3.0f, 1.0f, -2.0f};
    cases[0].distance = 5.0f;

    cases[1].desc.name = "terrain check 1";
    cases[1].normal = normalise({0.8f, 0.6f, 0.0f});
    cases[1].position = {-7.0f, 4.0f, 1.5f};
    cases[1].distance = 20.0f;

    cases[2].desc.name = "terrain check 2";
    cases[2].distance = 45.0f;
    cases[2].desc.macro = mt::Map();
    cases[2].desc.strength = mt::Map();
    cases[2].tex.macro = nullptr;
    cases[2].tex.strength = nullptr;

    cases[3].desc.name = "terrain check 3";
    cases[3].normal = normalise({0.1f, 0.9f, -0.3f});
    cases[3].distance = 12.0f;
    cases[3].desc.layerCount = 3;
    cases[3].desc.layers[0].weightChannel = 1;  // layer 0 reads 100 / 255 and layer 2 200 / 255: over 1
    cases[3].desc.layers[1].weightSlice = 3;     // past the slices: no weight
    cases[3].desc.layers[2] = base.layers[0];
    cases[3].desc.layers[2].weightSlice = 1;
    cases[3].desc.layers[2].weightChannel = 0;
    cases[3].desc.layers[2].roughness = 0.5f;
    cases[3].tex.layerColour[2] = &colour1;
    cases[3].tex.layerNormal[2] = &normal0;
    cases[3].desc.layers[2].colour = colour1.texture;
    cases[3].desc.baked = mt::Map();
    cases[3].tex.baked = nullptr;

    float want[kCases][kTargets][4];
    for (uint32_t i = 0; i < kCases; ++i)
        expected(cases[i], want[i]);

    PassDesc pass;
    pass.name = kPass;
    pass.colourCount = kTargets;
    for (uint32_t i = 0; i < kTargets; ++i)
        pass.colourFormats[i] = gfx::Format::rgba16Float;
    registerPass(pass);
    PassEntry entry;
    entry.pass = kPass;
    entry.module = "terrainsurfacecheck";
    addEntry(mt::model(), entry);

    Instance instances[kCases];
    for (uint32_t i = 0; i < kCases; ++i)
        instances[i] = mt::create(cases[i].desc);
    flush();

    gfx::Texture targets[kTargets];
    for (uint32_t i = 0; i < kTargets; ++i)
    {
        gfx::TextureDesc td;
        td.format = gfx::Format::rgba16Float;
        td.width = kCases;
        td.height = 1;
        td.usage = gfx::TextureUsage::colorTarget | gfx::TextureUsage::copySource;
        td.name = "terrain check: target";
        targets[i] = device->createTexture(td);
    }
    gfx::BufferDesc bd;
    bd.size = kTargets * kCases * 8;
    bd.memory = gfx::Memory::readback;
    bd.name = "terrain check: readback";
    const gfx::Buffer readback = device->createBuffer(bd);

    bool ok = readback && buffer() != 0;
    for (const Tex* t : all)
        ok = ok && t->texture;
    ok = ok && weights.texture;
    for (uint32_t i = 0; i < kTargets; ++i)
        ok = ok && targets[i];
    const gfx::Pipeline pipe = pipeline(mt::model(), kPass, State());
    for (uint32_t i = 0; i < kCases; ++i)
        ok = ok && instances[i];
    ok = ok && pipe;
    gfx::CommandList* const cmd = ok ? device->beginFrame() : nullptr;
    if (cmd)
    {
        gfx::PassDesc pd;
        pd.name = kPass;
        pd.colourCount = kTargets;
        for (uint32_t i = 0; i < kTargets; ++i)
        {
            pd.colour[i].texture = targets[i];
            pd.colour[i].load = gfx::LoadOp::clear;
        }
        ok = cmd->beginPass(pd);
        cmd->setPipeline(pipe);
        for (uint32_t i = 0; i < kCases; ++i)
        {
            const Case& c = cases[i];
            Push push{};
            push.header[0] = buffer();
            push.header[1] = address(instances[i]);
            push.position[0] = c.position.x;
            push.position[1] = c.position.y;
            push.position[2] = c.position.z;
            push.position[3] = c.distance;
            push.normal[0] = c.normal.x;
            push.normal[1] = c.normal.y;
            push.normal[2] = c.normal.z;
            cmd->setScissor(gfx::Rect{int32_t(i), 0, 1, 1});
            cmd->pushConstants(&push, sizeof(push));
            cmd->draw(3);
        }
        cmd->endPass();
        for (uint32_t i = 0; i < kTargets; ++i)
            ok = cmd->copyToBuffer(targets[i], 0, 0, readback, i * kCases * 8) && ok;
        ok = device->finish() && ok;
    }
    else
        ok = false;

    unsigned mismatches = 0;
    if (ok)
    {
        const uint16_t* halves = static_cast<const uint16_t*>(device->mapped(readback));
        static const char* const kTargetNames[kTargets] = {"colour, alpha", "normal, roughness",
                                                           "metalness, occlusion, clipped, shadow"};
        for (uint32_t t = 0; t < kTargets; ++t)
            for (uint32_t c = 0; c < kCases; ++c)
            {
                float got[4];
                for (int k = 0; k < 4; ++k)
                    got[k] = halfToFloat(halves[(t * kCases + c) * 4 + k]);
                const float* w = want[c][t];
                bool same = true;
                for (int k = 0; k < 4; ++k)
                    same = same && std::fabs(got[k] - w[k]) <= 4e-3f * std::fmax(1.0f, std::fabs(w[k]));
                if (!same)
                {
                    ++mismatches;
                    std::fprintf(stderr,
                                 "[rend-vk] material: terrain check case %u (%s) reads %.4f, %.4f, %.4f, %.4f; "
                                 "expected %.4f, %.4f, %.4f, %.4f\n",
                                 c, kTargetNames[t], got[0], got[1], got[2], got[3], w[0], w[1], w[2], w[3]);
                }
            }
    }

    for (Instance i : instances)
        destroy(i);
    for (gfx::Texture t : targets)
        device->destroy(t);
    for (const Tex* t : all)
        device->destroy(t->texture);
    device->destroy(weights.texture);
    device->destroy(readback);

    if (ok && mismatches == 0)
    {
        std::fprintf(stderr, "[rend-vk] material: check: %u terrain-surface cases evaluate on the GPU as expected\n",
                     kCases);
        std::fflush(stderr);
        return;
    }
    std::fprintf(stderr, "[rend-vk] material: terrain check FAILED (%s); C++ and the shaders disagree, stopping\n",
                 ok ? "results differ" : "the check could not run");
    std::fflush(stderr);
    std::abort();
}

} // namespace material
} // namespace rendvk
