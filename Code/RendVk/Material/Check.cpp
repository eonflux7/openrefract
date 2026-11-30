// rend-rewrite M3.3: the material system's start-up check; see Check.h. Shaders/materialcheck.slang.
//
// Four standard-surface cases, one pixel column each, drawn with the pipeline of each case's state:
//   0. every texture, factors that change each output, the uv transforms picking one texel of 2x2
//      textures with a nearest sampler, a vertex tangent, opaque;
//   1. no textures, cut out below the cutoff;
//   2. base colour and a normal map in the frame built from screen derivatives, blended;
//   3. a detail normal map alone, two-sided.
// The expected values are the formulas of Material/Standard.h evaluated here.
//
// Then four foliage-surface cases (M5.4, Material/Foliage.h), likewise into four targets:
//   0. every texture (the transmission mask among them), a vertex occlusion, cut out but kept;
//   1. no textures, cut out below the cutoff;
//   2. blended, with a strength above 1 that the block clamps, so nothing is reflected;
//   3. a normal map on a back face, its normal reversed as the scene entries reverse it.
#include "Check.h"

#include "Foliage.h"
#include "Material.h"
#include "Standard.h"

#include "../D3D9Off/Bridge.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace rendvk {
namespace material {

namespace {

constexpr uint32_t kCases = 4;
constexpr uint32_t kTargets = 3;
constexpr const char* kPass = "material check";
constexpr uint32_t kFoliageCases = 4;
constexpr uint32_t kFoliageTargets = 4;
constexpr const char* kFoliagePass = "material check: foliage";

// Shaders/materialcheck.slang, Push.
struct Push
{
    uint32_t materialBuffer;
    uint32_t address;
    uint32_t tangentSign;  // 0 none, 1 positive, 2 negative
    uint32_t backFace;     // foliage: the plane seen from below
    float vertexOcclusion;  // foliage
    uint32_t pad[3];
};
static_assert(sizeof(Push) == 32, "Push matches materialcheck.slang");

float srgbToLinear(uint8_t v)
{
    const float c = v / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float unorm(uint8_t v)
{
    return v / 255.0f;
}

struct V3
{
    float x, y, z;
};

V3 normalise(V3 v)
{
    const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return {v.x / l, v.y / l, v.z / l};
}

// Shaders/material.slang, decodeNormal and reorient.
V3 decodeNormal(uint8_t r, uint8_t g, float scale)
{
    const float x = unorm(r) * 2.0f - 1.0f;
    const float y = unorm(g) * 2.0f - 1.0f;
    const float z = std::sqrt(std::fmax(0.0f, std::fmin(1.0f, 1.0f - x * x - y * y)));
    return normalise({x * scale, y * scale, z});
}

V3 reorient(V3 base, V3 detail)
{
    const V3 t{base.x, base.y, base.z + 1.0f};
    const V3 u{-detail.x, -detail.y, detail.z};
    const float k = (t.x * u.x + t.y * u.y + t.z * u.z) / t.z;
    return normalise({t.x * k - u.x, t.y * k - u.y, t.z * k - u.z});
}

// The check plane's frame (materialcheck.slang): tangent +x, bitangent +z, normal +y.
V3 toWorld(V3 n)
{
    return normalise({n.x, n.z, n.y});
}

// A tangent-space normal in the frame of Shaders/material.slang's tangentFrame for the plane's
// vertex tangent +x with sign `sign` and the normal `up` (+y, or -y for a back face): tangent t,
// bitangent sign * cross(normal, t).
V3 toWorldFrame(V3 n, float sign, float up)
{
    const V3 normal{0.0f, up, 0.0f};
    const V3 t{1.0f, 0.0f, 0.0f};
    const V3 b{(normal.y * t.z - normal.z * t.y) * sign, (normal.z * t.x - normal.x * t.z) * sign,
               (normal.x * t.y - normal.y * t.x) * sign};
    return normalise({n.x * t.x + n.y * b.x + n.z * normal.x, n.x * t.y + n.y * b.y + n.z * normal.y,
                      n.x * t.z + n.y * b.z + n.z * normal.z});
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

// One texture of `w` by `h` texels of four bytes each, in memory order.
gfx::Texture texture(gfx::Device& device, gfx::Format format, uint32_t w, uint32_t h, const uint8_t* texels,
                     const char* name)
{
    gfx::TextureDesc td;
    td.format = format;
    td.width = w;
    td.height = h;
    td.name = name;
    const gfx::Texture t = device.createTexture(td);
    if (t)
        device.upload(t, 0, 0, texels);
    return t;
}

// The foliage surface's cases (the file's comment); adds their differences to `mismatches`.
// Returns false when the check could not run.
bool foliageCheck(gfx::Device& device, gfx::Texture base, gfx::Texture base1, gfx::Texture normal, gfx::Texture orm,
                  gfx::Texture mask, unsigned& mismatches)
{
    using gfx::Format;
    gfx::SamplerDesc nearest;
    nearest.magFilter = nearest.minFilter = gfx::Filter::nearest;
    nearest.mipFilter = gfx::MipFilter::none;

    foliage::Desc cases[kFoliageCases];
    const uint32_t tangentSign[kFoliageCases] = {2, 1, 0, 1};
    const uint32_t backFace[kFoliageCases] = {0, 0, 0, 1};
    const float vertexOcclusion[kFoliageCases] = {0.6f, 1.0f, 1.0f, 1.0f};
    {
        foliage::Desc& c = cases[0];
        c.name = "material check: foliage 0";
        c.baseColour = base;
        c.normal = normal;
        c.orm = orm;
        c.transmission = mask;
        const float baseFactor[4] = {0.5f, 1.0f, 1.0f, 1.0f};
        std::memcpy(c.baseColourFactor, baseFactor, sizeof(baseFactor));
        const float transmission[3] = {0.9f, 1.0f, 0.5f};
        std::memcpy(c.transmissionColour, transmission, sizeof(transmission));
        c.transmissionStrength = 0.6f;
        c.roughness[0] = 0.2f;
        c.roughness[1] = 0.8f;
        c.occlusionStrength = 0.5f;
        c.vertexOcclusionStrength = 0.75f;
        c.normalScale = 0.8f;
        c.texcoordSet = 3;
        const float uv[4] = {0.0f, 0.0f, 0.6f, 0.4f};  // texel (1, 0)
        std::memcpy(c.uvTransform, uv, sizeof(uv));
        c.sampler = nearest;
    }
    {
        foliage::Desc& c = cases[1];
        c.name = "material check: foliage 1";
        const float baseFactor[4] = {0.1f, 0.2f, 0.3f, 0.3f};
        std::memcpy(c.baseColourFactor, baseFactor, sizeof(baseFactor));
        const float transmission[3] = {1.0f, 0.8f, 0.5f};
        std::memcpy(c.transmissionColour, transmission, sizeof(transmission));
        c.transmissionStrength = 0.3f;
    }
    {
        foliage::Desc& c = cases[2];
        c.name = "material check: foliage 2";
        c.baseColour = base1;
        c.baseColourFactor[3] = 0.5f;
        c.transmissionStrength = 1.5f;
        c.sampler = nearest;
        c.state.alpha = AlphaMode::blended;
    }
    {
        foliage::Desc& c = cases[3];
        c.name = "material check: foliage 3";
        c.normal = normal;
        c.baseColourFactor[0] = c.baseColourFactor[1] = c.baseColourFactor[2] = 0.7f;
        c.transmissionStrength = 0.0f;
        c.sampler = nearest;
    }

    // Expected: reflected colour and alpha; normal and roughness; transmission and occlusion;
    // clipped, metalness, set.
    float want[kFoliageCases][kFoliageTargets][4];
    {
        const float b[3] = {0.5f * srgbToLinear(188), srgbToLinear(128), srgbToLinear(55)};
        const float s = 0.6f * unorm(128);
        const V3 n0 = toWorldFrame(decodeNormal(160, 96, 0.8f), -1.0f, 1.0f);
        const float occlusion = (1.0f + (unorm(128) - 1.0f) * 0.5f) * (1.0f + (0.6f - 1.0f) * 0.75f);
        const float w0[kFoliageTargets][4] = {
            {b[0] * (1.0f - s), b[1] * (1.0f - s), b[2] * (1.0f - s), 1.0f},
            {n0.x, n0.y, n0.z, 0.2f + 0.6f * unorm(64)},
            {0.9f * b[0] * s, 1.0f * b[1] * s, 0.5f * b[2] * s, occlusion},
            {0.0f, 0.0f, 3.0f, 0.0f}};
        std::memcpy(want[0], w0, sizeof(w0));
        const float w1[kFoliageTargets][4] = {{0.1f * 0.7f, 0.2f * 0.7f, 0.3f * 0.7f, 1.0f},
                                              {0.0f, 1.0f, 0.0f, 0.6f},
                                              {0.1f * 0.3f, 0.8f * 0.2f * 0.3f, 0.5f * 0.3f * 0.3f, 1.0f},
                                              {1.0f, 0.0f, 0.0f, 0.0f}};
        std::memcpy(want[1], w1, sizeof(w1));
        const float w2[kFoliageTargets][4] = {
            {0.0f, 0.0f, 0.0f, unorm(200) * 0.5f},
            {0.0f, 1.0f, 0.0f, 0.6f},
            {srgbToLinear(188), srgbToLinear(128), srgbToLinear(55), 1.0f},
            {0.0f, 0.0f, 0.0f, 0.0f}};
        std::memcpy(want[2], w2, sizeof(w2));
        const V3 n3 = toWorldFrame(decodeNormal(160, 96, 1.0f), 1.0f, -1.0f);
        const float w3[kFoliageTargets][4] = {
            {0.7f, 0.7f, 0.7f, 1.0f}, {n3.x, n3.y, n3.z, 0.6f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 0.0f}};
        std::memcpy(want[3], w3, sizeof(w3));
    }

    PassDesc pass;
    pass.name = kFoliagePass;
    pass.colourCount = kFoliageTargets;
    for (uint32_t i = 0; i < kFoliageTargets; ++i)
        pass.colourFormats[i] = Format::rgba16Float;
    registerPass(pass);
    PassEntry entry;
    entry.pass = kFoliagePass;
    entry.module = "materialcheck";
    entry.fragmentEntry = "psFoliage";
    addEntry(foliage::model(), entry);

    Instance instances[kFoliageCases];
    for (uint32_t i = 0; i < kFoliageCases; ++i)
        instances[i] = foliage::create(cases[i]);
    flush();

    gfx::Texture targets[kFoliageTargets];
    for (uint32_t i = 0; i < kFoliageTargets; ++i)
    {
        gfx::TextureDesc td;
        td.format = Format::rgba16Float;
        td.width = kFoliageCases;
        td.height = 1;
        td.usage = gfx::TextureUsage::colorTarget | gfx::TextureUsage::copySource;
        td.name = "material check: foliage target";
        targets[i] = device.createTexture(td);
    }
    gfx::BufferDesc bd;
    bd.size = kFoliageTargets * kFoliageCases * 8;
    bd.memory = gfx::Memory::readback;
    bd.name = "material check: foliage readback";
    const gfx::Buffer readback = device.createBuffer(bd);

    bool ok = readback && buffer() != 0;
    for (uint32_t i = 0; i < kFoliageTargets; ++i)
        ok = ok && targets[i];
    for (uint32_t i = 0; i < kFoliageCases; ++i)
        ok = ok && instances[i] && pipeline(foliage::model(), kFoliagePass, cases[i].state);
    gfx::CommandList* const cmd = ok ? device.beginFrame() : nullptr;
    if (cmd)
    {
        gfx::PassDesc pd;
        pd.name = kFoliagePass;
        pd.colourCount = kFoliageTargets;
        for (uint32_t i = 0; i < kFoliageTargets; ++i)
        {
            pd.colour[i].texture = targets[i];
            pd.colour[i].load = gfx::LoadOp::clear;
        }
        ok = cmd->beginPass(pd);
        for (uint32_t i = 0; i < kFoliageCases; ++i)
        {
            cmd->setPipeline(pipeline(foliage::model(), kFoliagePass, cases[i].state));
            cmd->setScissor(gfx::Rect{int32_t(i), 0, 1, 1});
            const Push push{buffer(), address(instances[i]), tangentSign[i], backFace[i], vertexOcclusion[i], {0, 0, 0}};
            cmd->pushConstants(&push, sizeof(push));
            cmd->draw(3);
        }
        cmd->endPass();
        for (uint32_t i = 0; i < kFoliageTargets; ++i)
            ok = cmd->copyToBuffer(targets[i], 0, 0, readback, i * kFoliageCases * 8) && ok;
        ok = device.finish() && ok;
    }
    else
        ok = false;

    if (ok)
    {
        const uint16_t* halves = static_cast<const uint16_t*>(device.mapped(readback));
        static const char* const kTargetNames[kFoliageTargets] = {"colour, alpha", "normal, roughness",
                                                                  "transmission, occlusion", "clipped, metalness, set"};
        for (uint32_t t = 0; t < kFoliageTargets; ++t)
            for (uint32_t c = 0; c < kFoliageCases; ++c)
            {
                float got[4];
                for (int k = 0; k < 4; ++k)
                    got[k] = halfToFloat(halves[(t * kFoliageCases + c) * 4 + k]);
                const float* w = want[c][t];
                bool same = true;
                for (int k = 0; k < 4; ++k)
                    same = same && std::fabs(got[k] - w[k]) <= 4e-3f;
                if (!same)
                {
                    ++mismatches;
                    std::fprintf(stderr,
                                 "[rend-vk] material: check foliage case %u (%s) reads %.4f, %.4f, %.4f, %.4f; "
                                 "expected %.4f, %.4f, %.4f, %.4f\n",
                                 c, kTargetNames[t], got[0], got[1], got[2], got[3], w[0], w[1], w[2], w[3]);
                }
            }
    }

    for (Instance i : instances)
        destroy(i);
    for (gfx::Texture t : targets)
        device.destroy(t);
    device.destroy(readback);
    return ok;
}

} // namespace

void runCheck()
{
    gfx::Device* const device = bridge::device();
    if (!device)
        return;
    using gfx::Format;

    // Textures. The 2x2 colour textures hold the value a case reads at one texel and others
    // around it, so a wrong uv transform or a filtering sampler reads something else.
    const uint8_t baseTexels[16] = {0, 0, 0, 255, 55, 128, 188, 200, 255, 255, 255, 255, 0, 255, 0, 255};  // BGRA
    const uint8_t baseTexel[4] = {55, 128, 188, 200};
    const uint8_t detailTexels[16] = {0, 0, 0, 255, 255, 255, 255, 255, 128, 188, 255, 255, 30, 60, 90, 255};
    const uint8_t normalTexel[4] = {160, 96, 255, 255};
    const uint8_t detailNormalTexel[4] = {100, 180, 255, 255};
    const uint8_t ormTexel[4] = {128, 64, 255, 255};
    const gfx::Texture base = texture(*device, Format::bgra8Unorm, 2, 2, baseTexels, "material check: base colour");
    const gfx::Texture base1 = texture(*device, Format::bgra8Unorm, 1, 1, baseTexel, "material check: base colour 1x1");
    const gfx::Texture detail = texture(*device, Format::rgba8Unorm, 2, 2, detailTexels, "material check: detail colour");
    const gfx::Texture normal = texture(*device, Format::rgba8Unorm, 1, 1, normalTexel, "material check: normal");
    const gfx::Texture detailNormal =
        texture(*device, Format::rgba8Unorm, 1, 1, detailNormalTexel, "material check: detail normal");
    const gfx::Texture orm = texture(*device, Format::rgba8Unorm, 1, 1, ormTexel, "material check: ORM");
    const uint8_t maskTexel[4] = {128, 0, 0, 255};
    const gfx::Texture mask = texture(*device, Format::rgba8Unorm, 1, 1, maskTexel, "material check: transmission mask");

    gfx::SamplerDesc nearest;
    nearest.magFilter = nearest.minFilter = gfx::Filter::nearest;
    nearest.mipFilter = gfx::MipFilter::none;

    standard::Desc cases[kCases];
    uint32_t tangentSign[kCases] = {2, 1, 0, 2};
    {
        standard::Desc& c = cases[0];
        c.name = "material check 0";
        c.baseColour = base;
        c.normal = normal;
        c.orm = orm;
        c.detailColour = detail;
        c.detailNormal = detailNormal;
        const float baseFactor[4] = {0.5f, 1.0f, 1.0f, 0.8f};
        std::memcpy(c.baseColourFactor, baseFactor, sizeof(baseFactor));
        c.detailColourFactor[0] = c.detailColourFactor[1] = c.detailColourFactor[2] = 2.0f;
        c.roughness[0] = 0.2f;
        c.roughness[1] = 0.8f;
        c.metalness = 0.5f;
        c.occlusionStrength = 0.5f;
        c.detailNormalScale = 0.5f;
        c.texcoordSet = 2;
        c.detailTexcoordSet = 5;
        const float uv[4] = {0.0f, 0.0f, 0.6f, 0.4f};      // texel (1, 0)
        const float detailUv[4] = {0.0f, 0.0f, 0.4f, 0.6f};  // texel (0, 1)
        std::memcpy(c.uvTransform, uv, sizeof(uv));
        std::memcpy(c.detailUvTransform, detailUv, sizeof(detailUv));
        c.sampler = nearest;
    }
    {
        standard::Desc& c = cases[1];
        c.name = "material check 1";
        const float baseFactor[4] = {0.1f, 0.2f, 0.3f, 0.3f};
        std::memcpy(c.baseColourFactor, baseFactor, sizeof(baseFactor));
        c.alphaCutoff = 0.5f;
        c.state.alpha = AlphaMode::cutout;
    }
    {
        standard::Desc& c = cases[2];
        c.name = "material check 2";
        c.baseColour = base1;
        c.normal = normal;
        c.baseColourFactor[3] = 0.5f;
        c.normalScale = 0.7f;
        c.roughness[0] = 0.3f;
        c.roughness[1] = 0.6f;
        c.metalness = 0.25f;
        c.texcoordSet = 1;
        c.sampler = nearest;
        c.state.alpha = AlphaMode::blended;
    }
    {
        standard::Desc& c = cases[3];
        c.name = "material check 3";
        c.detailNormal = detailNormal;
        c.baseColourFactor[0] = c.baseColourFactor[1] = c.baseColourFactor[2] = 0.7f;
        c.detailTexcoordSet = 3;
        const float detailUv[4] = {0.0f, 0.0f, 0.5f, 0.5f};
        std::memcpy(c.detailUvTransform, detailUv, sizeof(detailUv));
        c.state.twoSided = true;
    }

    // Expected: colour and alpha, normal and roughness, metalness, occlusion, clipped, sets.
    float want[kCases][kTargets][4];
    {
        const float b[3] = {srgbToLinear(188), srgbToLinear(128), srgbToLinear(55)};
        const float d[3] = {srgbToLinear(128), srgbToLinear(188), srgbToLinear(255)};
        const V3 n0 = toWorld(reorient(decodeNormal(160, 96, 1.0f), decodeNormal(100, 180, 0.5f)));
        const float w0[kTargets][4] = {
            {0.5f * b[0] * 2.0f * d[0], b[1] * 2.0f * d[1], b[2] * 2.0f * d[2], 1.0f},
            {n0.x, n0.y, n0.z, 0.2f + 0.6f * unorm(64)},
            {0.5f, 1.0f + (unorm(128) - 1.0f) * 0.5f, 0.0f, 2.0f + 5.0f * 16.0f}};
        std::memcpy(want[0], w0, sizeof(w0));
        const float w1[kTargets][4] = {{0.1f, 0.2f, 0.3f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 1.0f, 0.0f}};
        std::memcpy(want[1], w1, sizeof(w1));
        const V3 n2 = toWorld(decodeNormal(160, 96, 0.7f));
        const float w2[kTargets][4] = {
            {b[0], b[1], b[2], unorm(200) * 0.5f}, {n2.x, n2.y, n2.z, 0.6f}, {0.25f, 1.0f, 0.0f, 1.0f}};
        std::memcpy(want[2], w2, sizeof(w2));
        const V3 n3 = toWorld(decodeNormal(100, 180, 1.0f));
        const float w3[kTargets][4] = {{0.7f, 0.7f, 0.7f, 1.0f}, {n3.x, n3.y, n3.z, 1.0f}, {0.0f, 1.0f, 0.0f, 48.0f}};
        std::memcpy(want[3], w3, sizeof(w3));
    }

    // The pass, the model's entry for it, and the instances.
    PassDesc pass;
    pass.name = kPass;
    pass.colourCount = kTargets;
    for (uint32_t i = 0; i < kTargets; ++i)
        pass.colourFormats[i] = Format::rgba16Float;
    registerPass(pass);
    PassEntry entry;
    entry.pass = kPass;
    entry.module = "materialcheck";
    addEntry(standard::model(), entry);

    Instance instances[kCases];
    for (uint32_t i = 0; i < kCases; ++i)
        instances[i] = standard::create(cases[i]);
    flush();

    gfx::Texture targets[kTargets];
    for (uint32_t i = 0; i < kTargets; ++i)
    {
        gfx::TextureDesc td;
        td.format = Format::rgba16Float;
        td.width = kCases;
        td.height = 1;
        td.usage = gfx::TextureUsage::colorTarget | gfx::TextureUsage::copySource;
        td.name = "material check: target";
        targets[i] = device->createTexture(td);
    }
    gfx::BufferDesc bd;
    bd.size = kTargets * kCases * 8;
    bd.memory = gfx::Memory::readback;
    bd.name = "material check: readback";
    const gfx::Buffer readback = device->createBuffer(bd);

    bool ok = base && base1 && detail && normal && detailNormal && orm && readback && buffer() != 0;
    for (uint32_t i = 0; i < kTargets; ++i)
        ok = ok && targets[i];
    for (uint32_t i = 0; i < kCases; ++i)
        ok = ok && instances[i] && pipeline(standard::model(), kPass, cases[i].state);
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
        for (uint32_t i = 0; i < kCases; ++i)
        {
            cmd->setPipeline(pipeline(standard::model(), kPass, cases[i].state));
            cmd->setScissor(gfx::Rect{int32_t(i), 0, 1, 1});
            const Push push{buffer(), address(instances[i]), tangentSign[i], 0, 1.0f, {0, 0, 0}};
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
                                                           "metalness, occlusion, clipped, sets"};
        for (uint32_t t = 0; t < kTargets; ++t)
            for (uint32_t c = 0; c < kCases; ++c)
            {
                float got[4];
                for (int k = 0; k < 4; ++k)
                    got[k] = halfToFloat(halves[(t * kCases + c) * 4 + k]);
                const float* w = want[c][t];
                bool same = true;
                for (int k = 0; k < 4; ++k)
                    same = same && std::fabs(got[k] - w[k]) <= 4e-3f;
                if (!same)
                {
                    ++mismatches;
                    std::fprintf(stderr,
                                 "[rend-vk] material: check case %u (%s) reads %.4f, %.4f, %.4f, %.4f; expected "
                                 "%.4f, %.4f, %.4f, %.4f\n",
                                 c, kTargetNames[t], got[0], got[1], got[2], got[3], w[0], w[1], w[2], w[3]);
                }
            }
    }

    for (Instance i : instances)
        destroy(i);
    if (ok)
        ok = mask && foliageCheck(*device, base, base1, normal, orm, mask, mismatches);
    for (gfx::Texture t : targets)
        device->destroy(t);
    for (gfx::Texture t : {base, base1, detail, normal, detailNormal, orm, mask})
        device->destroy(t);
    device->destroy(readback);

    if (ok && mismatches == 0)
    {
        std::fprintf(stderr,
                     "[rend-vk] material: check: %u standard-surface and %u foliage-surface cases evaluate on the GPU "
                     "as expected\n",
                     kCases, kFoliageCases);
        std::fflush(stderr);
        return;
    }
    std::fprintf(stderr, "[rend-vk] material: check FAILED (%s); C++ and the shaders disagree, stopping\n",
                 ok ? "results differ" : "the check could not run");
    std::fflush(stderr);
    std::abort();
}

} // namespace material
} // namespace rendvk
