// rend-rewrite M3.4: the lighting's start-up check; see Check.h. Shaders/lightcheck.slang and
// Shaders/environment.slang (fillPs).
//
// Three frames, each filling a cube, filtering it into the environment (light::filter) and shading
// one row of cases:
//   1. a white furnace: radiance 1 everywhere, no sun. White and metallic surfaces reflect 1 at
//      every roughness and angle; others reflect what the model gives with the environment's
//      prefiltered radiance and irradiance both 1, with the DFG terms integrated here;
//   2. a sky of radiance 1 above the horizon and a black ground: the irradiance over pi at a normal
//      at angle t from straight up is (1 + cos t) / 2, which nine SH coefficients reproduce
//      exactly; a mirror facing up reflects the sky, one facing down the ground;
//   3. no environment, the sun alone: the BRDF evaluated here.
// The DFG table is compared texel by texel with the same integration here.
#include "Check.h"

#include "Light.h"

#include "../D3D9Off/Bridge.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rendvk {
namespace light {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr float kMinRoughness = 0.045f;  // Shaders/lighting.slang
constexpr uint32_t kDfgSize = 64;        // Environment.cpp
constexpr uint32_t kDfgSamples = 1024;

// Shaders/lightcheck.slang, Case and Push.
struct Case
{
    float normal[4];
    float view[4];
    float base[4];
    float surface[4];
};
static_assert(sizeof(Case) == 64, "Case matches lightcheck.slang");

struct Push
{
    uint32_t caseBuffer;
    uint32_t caseOffset;
    uint32_t lightBuffer;
    uint32_t lightOffset;
};

// Shaders/environment.slang, Push (Environment.cpp).
struct FillPush
{
    uint32_t source, sampler, face, mode;
    float roughness, sourceSize;
    uint32_t sampleCount;
    float sourceMips;
    float value[4];
    float value2[4];
    float invSize[2];
    float shMip, pad;
};
static_assert(sizeof(FillPush) == 80, "FillPush matches environment.slang");

struct V3
{
    double x, y, z;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 normalise(V3 a) { return a * (1.0 / std::sqrt(dot(a, a))); }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

// The model of Shaders/lighting.slang, in doubles.
double distributionGgx(double noH, double a)
{
    const double a2 = a * a;
    const double d = (noH * a2 - noH) * noH + 1.0;
    return a2 / (kPi * d * d);
}

double visibilitySmithGgx(double noV, double noL, double a)
{
    const double a2 = a * a;
    return 0.5 / (noL * std::sqrt(noV * noV * (1.0 - a2) + a2) + noV * std::sqrt(noL * noL * (1.0 - a2) + a2));
}

double radicalInverse(uint32_t bits)
{
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return double(bits) * 2.3283064365386963e-10;
}

// Karis's split-sum scale and bias, integrated as Shaders/environment.slang's dfgPs integrates them.
void dfg(double noV, double roughness, double& scale, double& bias)
{
    const double a = roughness * roughness;
    const V3 v{std::sqrt(1.0 - noV * noV), 0.0, noV};
    scale = bias = 0.0;
    for (uint32_t i = 0; i < kDfgSamples; ++i)
    {
        const double xi0 = (i + 0.5) / kDfgSamples, xi1 = radicalInverse(i);
        const double phi = 2.0 * kPi * xi0;
        const double cosTheta = std::sqrt((1.0 - xi1) / (1.0 + (a * a - 1.0) * xi1));
        const double sinTheta = std::sqrt(1.0 - cosTheta * cosTheta);
        // The frame around n = +z built as the shader builds it, so both sum the same samples.
        const V3 n{0, 0, 1};
        const V3 up{0, 1, 0};
        const V3 t = normalise(cross(up, n));
        const V3 b = cross(n, t);
        const V3 h = normalise(t * (sinTheta * std::cos(phi)) + b * (sinTheta * std::sin(phi)) + n * cosTheta);
        const double voH = clampd(dot(v, h), 0.0, 1.0);
        const V3 l = h * (2.0 * voH) - v;
        const double noL = clampd(l.z, 0.0, 1.0);
        const double noH = clampd(h.z, 0.0, 1.0);
        if (noL <= 0.0)
            continue;
        const double g = 4.0 * visibilitySmithGgx(noV, noL, a) * noL * voH / std::fmax(noH, 1e-6);
        const double fc = std::pow(1.0 - voH, 5.0);
        scale += (1.0 - fc) * g;
        bias += fc * g;
    }
    scale /= kDfgSamples;
    bias /= kDfgSamples;
}

struct Surface
{
    V3 n, v;
    double base[3];
    double metalness, roughness, occlusion, shadow;
    double transmission;  // grey (M5.4)
    double specularOcclusion;
};

// The shading of Shaders/lighting.slang, shade(), with an environment whose prefiltered radiance
// and irradiance over pi are `env` in every direction (0: none), and a sun of `sun` lux travelling
// along `sunDirection` (null: none). Exposure 1, intensity 1.
void reference(const Surface& s, double env, const V3* sunDirection, double sun, double out[3])
{
    const double noV = clampd(dot(s.n, s.v), 1e-4, 1.0);
    const double r = clampd(s.roughness, kMinRoughness, 1.0);
    const double a = r * r;
    double A = 1.0, B = 0.0;
    if (env > 0.0)
        dfg(noV, r, A, B);
    const double ess = A + B, ems = 1.0 - ess;
    for (int c = 0; c < 3; ++c)
    {
        const double f0 = 0.04 + (s.base[c] - 0.04) * s.metalness;
        const double kd = s.base[c] * (1.0 - s.metalness);
        const double fssEss = f0 * A + B;
        const double fAvg = f0 + (1.0 - f0) / 21.0;
        const double fmsEms = ems * fssEss * fAvg / (1.0 - fAvg * ems);
        double colour = 0.0;
        if (sunDirection && s.shadow > 0.0)
        {
            const V3 l = (*sunDirection) * -1.0;
            const double noL = clampd(dot(s.n, l), 0.0, 1.0);
            if (noL > 0.0)
            {
                const V3 h = normalise(s.v + l);
                const double noH = clampd(dot(s.n, h), 0.0, 1.0);
                const double voH = clampd(dot(s.v, h), 0.0, 1.0);
                const double f = f0 + (1.0 - f0) * std::pow(1.0 - voH, 5.0);
                const double spec = distributionGgx(noH, a) * visibilitySmithGgx(noV, noL, a) * f *
                                    (1.0 + f0 * (1.0 / std::fmax(ess, 1e-4) - 1.0)) * s.specularOcclusion;
                colour += (kd / kPi + spec) * sun * noL * s.shadow;
            }
        }
        if (s.transmission > 0.0)
        {
            // Diffuse transmission: the back face lit as a Lambert term about the reversed normal.
            if (sunDirection && s.shadow > 0.0)
                colour += s.transmission / kPi * sun * clampd(dot(s.n, *sunDirection), 0.0, 1.0) * s.shadow;
            colour += s.transmission * env * s.occlusion;
        }
        if (env > 0.0)
        {
            const double so =
                clampd(std::pow(noV + s.occlusion, std::exp2(-16.0 * a - 1.0)) - 1.0 + s.occlusion, 0.0, 1.0);
            const double diffuse = kd * (1.0 - fssEss - fmsEms) * env;
            const double specular = (fssEss + fmsEms) * env;
            colour += diffuse * s.occlusion + specular * so * s.specularOcclusion;
        }
        out[c] = colour;
    }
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

Case makeCase(V3 n, V3 v, double base, double metalness, double roughness, double occlusion, double shadow,
              bool irradiance = false, double transmission = 0.0, double specularOcclusion = 1.0)
{
    Case c{};
    n = normalise(n);
    v = normalise(v);
    const float nn[4] = {float(n.x), float(n.y), float(n.z), irradiance ? 1.0f : 0.0f};
    const float vv[4] = {float(v.x), float(v.y), float(v.z), float(specularOcclusion)};
    const float bb[4] = {float(base), float(base), float(base), float(metalness)};
    const float ss[4] = {float(roughness), float(occlusion), float(shadow), float(transmission)};
    std::memcpy(c.normal, nn, sizeof(nn));
    std::memcpy(c.view, vv, sizeof(vv));
    std::memcpy(c.base, bb, sizeof(bb));
    std::memcpy(c.surface, ss, sizeof(ss));
    return c;
}

Surface surfaceOf(const Case& c)
{
    Surface s;
    s.n = normalise({c.normal[0], c.normal[1], c.normal[2]});
    s.v = normalise({c.view[0], c.view[1], c.view[2]});
    for (int i = 0; i < 3; ++i)
        s.base[i] = c.base[i];
    s.metalness = c.base[3];
    s.roughness = c.surface[0];
    s.occlusion = c.surface[1];
    s.shadow = c.surface[2];
    s.transmission = c.surface[3];
    s.specularOcclusion = c.view[3];
    return s;
}

// One frame of the check: its environment, cases and expected values.
struct Frame
{
    const char* name;
    int environment;  // 0 none, 1 uniform, 2 sky over a black ground
    bool sun;
    std::vector<Case> cases;
    std::vector<double> expected;  // three per case
    double tolerance;              // absolute, and relative above 1
};

} // namespace

void runCheck()
{
    gfx::Device* const device = bridge::device();
    if (!device)
        return;

    const V3 up{0, 1, 0};
    const V3 sunDirection = normalise({0.3, -0.8, 0.5});
    const double sunLux = kPi;

    Frame frames[3];
    {
        Frame& f = frames[0];
        f.name = "white furnace";
        f.environment = 1;
        f.sun = false;
        f.tolerance = 0.02;
        for (double r : {0.0, 0.25, 0.5, 1.0})
            for (V3 v : {up, V3{0.0, 0.3, 1.0}})
            {
                f.cases.push_back(makeCase(up, v, 1.0, 1.0, r, 1.0, 1.0));  // white metal
                f.cases.push_back(makeCase(up, v, 1.0, 0.0, r, 1.0, 1.0));  // white dielectric
            }
        f.cases.push_back(makeCase(up, {0.0, 0.7, 0.7}, 0.5, 0.0, 0.5, 1.0, 1.0));
        f.cases.push_back(makeCase(up, {0.0, 0.7, 0.7}, 0.2, 0.0, 0.1, 1.0, 1.0));
        f.cases.push_back(makeCase(up, {0.0, 0.4, 0.9}, 0.8, 1.0, 0.3, 1.0, 1.0));
        f.cases.push_back(makeCase(up, {0.0, 0.7, 0.7}, 1.0, 0.0, 0.5, 0.5, 1.0));  // occluded
        f.cases.push_back(makeCase(up, {0.0, 0.2, 0.9}, 0.7, 1.0, 0.2, 0.3, 1.0));
        // Thin surfaces (M5.4): what they transmit adds to what they reflect; reflection plus
        // transmission within 1 stays below the furnace's 1.
        f.cases.push_back(makeCase(up, {0.0, 0.7, 0.7}, 0.45, 0.0, 0.6, 1.0, 1.0, false, 0.4));
        f.cases.push_back(makeCase(up, {0.0, 0.4, 0.9}, 0.3, 0.0, 0.8, 0.6, 1.0, false, 0.5));
        // Specular occlusion: the hidden reflection is absorbed, at a grazing view too.
        f.cases.push_back(makeCase(up, {0.0, 0.15, 0.99}, 0.1, 0.0, 0.95, 1.0, 1.0, false, 0.0, 0.35));
        f.cases.push_back(makeCase(up, {0.0, 0.4, 0.9}, 0.8, 1.0, 0.3, 1.0, 1.0, false, 0.0, 0.5));
        for (const Case& c : f.cases)
        {
            double out[3];
            reference(surfaceOf(c), 1.0, nullptr, 0.0, out);
            f.expected.insert(f.expected.end(), out, out + 3);
        }
    }
    {
        Frame& f = frames[1];
        f.name = "sky over a black ground";
        f.environment = 2;
        f.sun = false;
        f.tolerance = 0.03;
        for (double t : {0.0, 45.0, 90.0, 135.0, 180.0})
        {
            const double rad = t * kPi / 180.0;
            f.cases.push_back(makeCase({std::sin(rad), std::cos(rad), 0.0}, up, 1.0, 0.0, 1.0, 1.0, 1.0, true));
            const double e = (1.0 + std::cos(rad)) * 0.5;
            f.expected.insert(f.expected.end(), {e, e, e});
        }
        // Mirrors: one facing up reflects the sky, one facing down the ground.
        f.cases.push_back(makeCase(up, up, 1.0, 1.0, 0.0, 1.0, 1.0));
        f.expected.insert(f.expected.end(), {1.0, 1.0, 1.0});
        f.cases.push_back(makeCase({0, -1, 0}, {0, -1, 0}, 1.0, 1.0, 0.0, 1.0, 1.0));
        f.expected.insert(f.expected.end(), {0.0, 0.0, 0.0});
        // Mirrors seen from above that reflect 30 degrees above and below the horizon, along the
        // side faces.
        f.cases.push_back(makeCase({0.5, 0.866025, 0.0}, up, 1.0, 1.0, 0.0, 1.0, 1.0));
        f.expected.insert(f.expected.end(), {1.0, 1.0, 1.0});
        f.cases.push_back(makeCase({0.0, 0.5, 0.866025}, up, 1.0, 1.0, 0.0, 1.0, 1.0));
        f.expected.insert(f.expected.end(), {0.0, 0.0, 0.0});
    }
    {
        Frame& f = frames[2];
        f.name = "the sun alone";
        f.environment = 0;
        f.sun = true;
        f.tolerance = 2e-3;
        const V3 l = sunDirection * -1.0;
        const V3 mirror = l * -1.0 + up * (2.0 * dot(l, up));  // the sun reflected about +y
        f.cases.push_back(makeCase(l, l, 1.0, 0.0, 1.0, 1.0, 1.0));           // facing the sun
        f.cases.push_back(makeCase(up, {0.2, 0.9, 0.1}, 0.5, 0.0, 0.5, 1.0, 1.0));
        f.cases.push_back(makeCase(up, mirror, 0.9, 1.0, 0.3, 1.0, 1.0));     // on the highlight
        f.cases.push_back(makeCase(up, mirror, 0.04, 0.0, 0.2, 1.0, 1.0));
        f.cases.push_back(makeCase(up, {-0.5, 0.5, 0.2}, 0.6, 0.5, 0.7, 1.0, 0.5));  // half shadowed
        f.cases.push_back(makeCase(up, {0.2, 0.9, 0.1}, 0.5, 0.0, 0.5, 1.0, 0.0));   // in shadow
        f.cases.push_back(makeCase({0, -1, 0}, {0, -1, 0}, 1.0, 0.0, 0.5, 1.0, 1.0));  // turned away
        // Thin surfaces (M5.4): lit from the front, the transmission adds nothing; lit from behind,
        // only it does, halved in half shadow.
        f.cases.push_back(makeCase(l, l, 0.4, 0.0, 0.7, 1.0, 1.0, false, 0.5));
        f.cases.push_back(makeCase(sunDirection, sunDirection, 0.4, 0.0, 0.7, 1.0, 1.0, false, 0.5));
        f.cases.push_back(makeCase(normalise({0.3, -0.2, 0.9}), {0.1, -0.1, 0.9}, 0.4, 0.0, 0.7, 1.0, 0.5, false, 0.6));
        f.cases.push_back(makeCase(up, mirror, 0.04, 0.0, 0.2, 1.0, 1.0, false, 0.0, 0.25));  // a weak highlight
        for (const Case& c : f.cases)
        {
            double out[3];
            reference(surfaceOf(c), 0.0, &sunDirection, sunLux, out);
            f.expected.insert(f.expected.end(), out, out + 3);
        }
    }

    // Resources.
    gfx::TextureDesc cube;
    cube.type = gfx::TextureType::cube;
    cube.format = kCaptureFormat;
    cube.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::colorTarget;
    cube.layers = 6;
    cube.width = cube.height = kCaptureSize;
    cube.mipLevels = kCaptureMips;
    cube.name = "light check: environment";
    const gfx::Texture source = device->createTexture(cube);

    gfx::PipelineDesc fill;
    fill.name = "light check: fill";
    fill.module = "environment";
    fill.vertexEntry = "fullscreenVs";
    fill.fragmentEntry = "fillPs";
    fill.colourCount = 1;
    fill.colourFormats[0] = kCaptureFormat;
    const gfx::Pipeline fillPipeline = device->createPipeline(fill);
    gfx::PipelineDesc shade = fill;
    shade.name = "light check: shade";
    shade.module = "lightcheck";
    shade.vertexEntry = "vsMain";
    shade.fragmentEntry = "psMain";
    shade.colourFormats[0] = gfx::Format::rgba32Float;
    const gfx::Pipeline shadePipeline = device->createPipeline(shade);

    uint32_t maxCases = 0;
    for (const Frame& f : frames)
        maxCases = f.cases.size() > maxCases ? uint32_t(f.cases.size()) : maxCases;
    gfx::TextureDesc td;
    td.format = gfx::Format::rgba32Float;
    td.usage = gfx::TextureUsage::colorTarget | gfx::TextureUsage::copySource;
    td.width = maxCases;
    td.name = "light check: target";
    const gfx::Texture target = device->createTexture(td);
    gfx::BufferDesc bd;
    bd.size = uint64_t(maxCases) * 16 * 3 + kDfgSize * kDfgSize * 4;
    bd.memory = gfx::Memory::readback;
    bd.name = "light check: readback";
    const gfx::Buffer readback = device->createBuffer(bd);
    const uint64_t dfgOffset = uint64_t(maxCases) * 16 * 3;

    bool ok = source && fillPipeline && shadePipeline && target && readback;
    unsigned mismatches = 0;
    for (uint32_t fi = 0; fi < 3 && ok; ++fi)
    {
        const Frame& f = frames[fi];
        gfx::CommandList* const cmd = device->beginFrame();
        if (!cmd)
        {
            ok = false;
            break;
        }
        invalidate();
        if (f.environment != 0)
        {
            for (uint32_t mip = 0; mip < kCaptureMips && ok; ++mip)
                for (uint32_t face = 0; face < 6 && ok; ++face)
                {
                    gfx::PassDesc pass;
                    pass.name = "light check: fill";
                    pass.colourCount = 1;
                    pass.colour[0].texture = source;
                    pass.colour[0].mip = mip;
                    pass.colour[0].layer = face;
                    pass.colour[0].load = gfx::LoadOp::discard;
                    ok = cmd->beginPass(pass);
                    FillPush push{};
                    push.face = face;
                    push.mode = f.environment == 1 ? 0 : 1;
                    push.value[0] = push.value[1] = push.value[2] = push.value[3] = 1.0f;
                    push.value2[3] = 1.0f;
                    push.invSize[0] = push.invSize[1] = 1.0f / float(kCaptureSize >> mip);
                    cmd->setPipeline(fillPipeline);
                    cmd->pushConstants(&push, sizeof(push));
                    cmd->draw(3);
                    cmd->endPass();
                }
            ok = ok && filter(*cmd, source);
        }

        gpu::LightFrame light{};
        if (f.sun)
        {
            light.sunDirection = {float(sunDirection.x), float(sunDirection.y), float(sunDirection.z), 1.0f};
            light.sunIlluminance = {float(sunLux), float(sunLux), float(sunLux), 0.0f};
        }
        light.exposure = {1.0f, 1.0f, 1.0f, 0.0f};
        describe(light);
        if (f.environment == 0)
            light.params.y = gpu::kEnvironmentNone;
        const gfx::TransientAllocation lightMemory = device->transient(sizeof(light), 256);
        const gfx::TransientAllocation caseMemory = device->transient(f.cases.size() * sizeof(Case), 256);
        ok = ok && lightMemory && caseMemory;
        if (ok)
        {
            std::memcpy(lightMemory.data, &light, sizeof(light));
            std::memcpy(caseMemory.data, f.cases.data(), f.cases.size() * sizeof(Case));
            gfx::PassDesc pass;
            pass.name = "light check: shade";
            pass.colourCount = 1;
            pass.colour[0].texture = target;
            pass.colour[0].load = gfx::LoadOp::clear;
            ok = cmd->beginPass(pass);
            const Push push{device->descriptor(caseMemory.buffer), uint32_t(caseMemory.offset),
                            device->descriptor(lightMemory.buffer), uint32_t(lightMemory.offset)};
            cmd->setPipeline(shadePipeline);
            cmd->pushConstants(&push, sizeof(push));
            cmd->draw(3);
            cmd->endPass();
            ok = cmd->copyToBuffer(target, 0, 0, readback, 0) && ok;
            if (fi == 0)
                ok = cmd->copyToBuffer(dfgTable(), 0, 0, readback, dfgOffset) && ok;
        }
        ok = device->finish() && ok;
        if (!ok)
            break;

        const float* got = static_cast<const float*>(device->mapped(readback));
        for (size_t c = 0; c < f.cases.size(); ++c)
        {
            bool same = true;
            for (int k = 0; k < 3; ++k)
            {
                const double want = f.expected[c * 3 + k];
                same = same && std::fabs(got[c * 4 + k] - want) <= f.tolerance * std::fmax(1.0, std::fabs(want));
            }
            if (!same)
            {
                ++mismatches;
                std::fprintf(stderr,
                             "[rend-vk] light: check %s, case %zu reads %.5f, %.5f, %.5f; expected %.5f, %.5f, %.5f\n",
                             f.name, c, got[c * 4], got[c * 4 + 1], got[c * 4 + 2], f.expected[c * 3],
                             f.expected[c * 3 + 1], f.expected[c * 3 + 2]);
            }
        }
        if (fi == 0)
        {
            const uint16_t* table = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(device->mapped(readback)) + dfgOffset);
            // Texels the lighting reads: none below row 3 (kMinRoughness), where grazing angles and
            // near-zero roughness make the integration ill-conditioned in floats.
            const uint32_t texels[][2] = {{3, 6}, {5, 10}, {32, 32}, {60, 50}, {15, 63}, {63, 3}};
            for (const auto& t : texels)
            {
                double scale = 0.0, bias = 0.0;
                dfg((t[0] + 0.5) / kDfgSize, (t[1] + 0.5) / kDfgSize, scale, bias);
                const float gs = halfToFloat(table[(t[1] * kDfgSize + t[0]) * 2]);
                const float gb = halfToFloat(table[(t[1] * kDfgSize + t[0]) * 2 + 1]);
                if (std::fabs(gs - scale) > 2e-3 || std::fabs(gb - bias) > 2e-3)
                {
                    ++mismatches;
                    std::fprintf(stderr,
                                 "[rend-vk] light: check DFG table at %u, %u reads %.5f, %.5f; expected %.5f, %.5f\n",
                                 t[0], t[1], gs, gb, scale, bias);
                }
            }
        }
    }

    invalidate();
    if (source)
        device->destroy(source);
    if (target)
        device->destroy(target);
    if (readback)
        device->destroy(readback);

    if (ok && mismatches == 0)
    {
        std::fprintf(stderr,
                     "[rend-vk] light: check: the white furnace, a sky over a black ground, the sun on %zu "
                     "materials (thin ones lit from behind among them) and the DFG table match their references\n",
                     frames[2].cases.size());
        std::fflush(stderr);
        return;
    }
    std::fprintf(stderr, "[rend-vk] light: check FAILED (%s); the shading is wrong, stopping\n",
                 ok ? "results differ" : "the check could not run");
    std::fflush(stderr);
    std::abort();
}

} // namespace light
} // namespace rendvk
