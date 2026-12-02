// rend-rewrite M6.6: the sun's cascaded shadow maps; see Shadow.h.
#include "Shadow.h"

#include "../D3D9Off/Bridge.h"
#include "../Heightfield/Heightfield.h"
#include "../Scene/AntiAliasing.h"
#include "../Scene/DepthViews.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rendvk {
namespace shadow {

namespace {

// What a quality draws.
struct Setting
{
    uint32_t cascades;
    uint32_t size;  // texels per side
    float reach;    // metres of view depth
};

constexpr Setting kSettings[] = {
    {0, 0, 0.0f},         // off
    {3, 1024, 150.0f},    // low
    {4, 1536, 175.0f},    // medium
    {4, 2048, 200.0f},    // high
};

// The split scheme's share of logarithmic splits, by default, and the distance its logarithmic part
// starts from.
constexpr float kSplitShare = 0.8f;
constexpr float kSplitStart = 1.0f;
// The band before the reach over which the baked visibility takes over, metres.
constexpr float kFarBand = 15.0f;
// The band at a cascade's edge over which the next one takes over, as a share of the layer.
constexpr float kEdgeBand = 0.06f;
// The sun's angular radius, radians (0.2665 degrees).
constexpr float kSunRadius = 0.004651f;
// The normal offset, texels of the cascade read.
constexpr float kNormalOffset = 1.5f;
// How far from its receiver an occluder is searched for, metres along the sun: the widest penumbra
// is this times the sun's angular diameter.
constexpr float kSearchDistance = 20.0f;
// The filter's smallest and largest radius, texels.
constexpr float kMinFilter = 1.5f;
constexpr float kMaxFilter = 12.0f;
// The most a cascade reaches up the sun beyond its sphere, metres, however high the ground stands
// above it or however low the sun is. The raster bias's clamp is a share of the depth range
// (Scene.h, kDepthViewBiasClamp), so it widens with this.
constexpr float kMaxPullback = 2500.0f;
// How far above the highest ground a caster may stand, metres: what stands on the ground (a tower,
// a tree on a peak) still casts into a cascade below it.
constexpr float kCasterHeight = 60.0f;
// A cascade's pullback is rounded up to this, metres, so its depth range changes in steps.
constexpr float kPullbackStep = 50.0f;
// A cascade's radius is rounded up to this, metres, so float noise in the fit never resizes it.
constexpr float kRadiusStep = 0.125f;

const char* const kPassNames[gpu::kShadowMaxCascades] = {"shadow cascade 0", "shadow cascade 1",
                                                         "shadow cascade 2", "shadow cascade 3"};

struct State
{
    Quality quality = Quality::high;
    bool settingsRead = false;
    bool debug = false;
    float splitShare = kSplitShare;
    gfx::Texture target;  // the cascade array
    uint32_t targetSize = 0;
    uint32_t targetLayers = 0;
    uint32_t compareSampler = 0;
    uint32_t pointSampler = 0;
    bool logged = false;
    // The heightfield's highest point, metres, for its generation (highestGround).
    uint64_t groundGeneration = ~0ull;
    float groundTop = 0.0f;
    bool groundKnown = false;
};

State& state()
{
    static State s;
    return s;
}

void readSettings()
{
    State& s = state();
    if (s.settingsRead)
        return;
    s.settingsRead = true;
    if (const char* q = std::getenv("BF2_REND_VK_SHADOWS"))
    {
        if (!std::strcmp(q, "off") || !std::strcmp(q, "0"))
            s.quality = Quality::off;
        else if (!std::strcmp(q, "low") || !std::strcmp(q, "1"))
            s.quality = Quality::low;
        else if (!std::strcmp(q, "medium") || !std::strcmp(q, "2"))
            s.quality = Quality::medium;
        else
            s.quality = Quality::high;
    }
    if (const char* d = std::getenv("BF2_REND_VK_SHADOW_DEBUG"))
        s.debug = std::atoi(d) != 0;
    if (const char* v = std::getenv("BF2_REND_VK_SHADOW_SPLIT"))
        s.splitShare = std::min(std::max(static_cast<float>(std::atof(v)), 0.0f), 1.0f);
}

float dot3(const float* a, const float* b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

void cross3(const float* a, const float* b, float* out)
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

bool normalise3(float* v)
{
    const float length = std::sqrt(dot3(v, v));
    if (length < 1e-6f)
        return false;
    v[0] /= length;
    v[1] /= length;
    v[2] /= length;
    return true;
}

// The heightfield's highest point, metres, and false when it has no regions. Scanned once per load.
bool highestGround(float& top)
{
    State& s = state();
    const uint64_t generation = heightfield::generation();
    if (generation != s.groundGeneration)
    {
        s.groundGeneration = generation;
        s.groundKnown = false;
        for (uint32_t i = 0; i < heightfield::regionCount(); ++i)
        {
            const heightfield::Region* r = heightfield::region(i);
            if (!r || r->samples.empty())
                continue;
            const uint16_t high = *std::max_element(r->samples.begin(), r->samples.end());
            const float metres = float(high) / 65535.0f * r->desc.heightScale + r->desc.heightOffset;
            s.groundTop = s.groundKnown ? std::max(s.groundTop, metres) : metres;
            s.groundKnown = true;
        }
    }
    top = s.groundTop;
    return s.groundKnown;
}

// Makes the cascade array and the samplers when the setting's size or count changed. False when it
// cannot be made (logged by the graphics layer).
bool prepareTarget(gfx::Device& device, const Setting& setting)
{
    State& s = state();
    if (!s.compareSampler)
    {
        gfx::SamplerDesc compare;
        compare.addressU = compare.addressV = compare.addressW = gfx::AddressMode::clamp;
        compare.mipFilter = gfx::MipFilter::none;
        compare.compare = true;
        compare.compareOp = gfx::CompareOp::greaterEqual;  // lit where the receiver is as near the sun
        s.compareSampler = device.sampler(compare);
        gfx::SamplerDesc point;
        point.magFilter = point.minFilter = gfx::Filter::nearest;
        point.mipFilter = gfx::MipFilter::none;
        point.addressU = point.addressV = point.addressW = gfx::AddressMode::clamp;
        s.pointSampler = device.sampler(point);
    }
    if (s.target && s.targetSize == setting.size && s.targetLayers == setting.cascades)
        return true;
    device.destroy(s.target);
    gfx::TextureDesc td;
    td.format = scene::kDepthViewFormat;
    td.usage = gfx::TextureUsage::depthTarget | gfx::TextureUsage::sampled;
    td.width = td.height = setting.size;
    td.layers = setting.cascades;
    td.array = true;
    td.name = "shadow cascades";
    s.target = device.createTexture(td);
    s.targetSize = s.target ? setting.size : 0;
    s.targetLayers = s.target ? setting.cascades : 0;
    if (s.target)
    {
        std::fprintf(stderr, "[rend-vk] shadows: %u cascades of %u squared to %.0f m (%.0f MB)\n", setting.cascades,
                     setting.size, setting.reach,
                     double(setting.size) * setting.size * 4.0 * setting.cascades / (1024.0 * 1024.0));
        std::fflush(stderr);
    }
    return bool(s.target);
}

// The cascade around the sphere at `centre` of `radius`, along the sun's basis `right`, `up`,
// `forward`, `size` texels across, reaching `pullback` metres up the sun beyond the sphere: its view
// for the depth views and its block for the shader.
void fitCascade(const float* centreIn, float radius, const float* right, const float* up, const float* forward,
                uint32_t size, float pullback, scene::View& view, gpu::ShadowCascade& out)
{
    const float side = 2.0f * radius;
    const float texel = side / float(size);
    // The centre snapped to whole texels across the sun, so the cascade's texels stay put in the world.
    const float x = dot3(centreIn, right);
    const float y = dot3(centreIn, up);
    const float dx = std::floor(x / texel + 0.5f) * texel - x;
    const float dy = std::floor(y / texel + 0.5f) * texel - y;
    float centre[3];
    for (int i = 0; i < 3; ++i)
        centre[i] = centreIn[i] + right[i] * dx + up[i] * dy;

    // The view from up the sun: from `back` before the centre to `radius` beyond it.
    const float back = radius + pullback;
    const float nearPlane = 0.0f;
    const float farPlane = back + radius;
    const float eye[3] = {centre[0] - forward[0] * back, centre[1] - forward[1] * back,
                          centre[2] - forward[2] * back};
    // D3D's left-handed look-at, row vectors (DepthViews.cpp's test view).
    const float worldToView[16] = {right[0], up[0], forward[0], 0.0f,
                                   right[1], up[1], forward[1], 0.0f,
                                   right[2], up[2], forward[2], 0.0f,
                                   -dot3(right, eye), -dot3(up, eye), -dot3(forward, eye), 1.0f};
    const float range = farPlane - nearPlane;
    const float projection[16] = {2.0f / side, 0.0f, 0.0f, 0.0f,
                                  0.0f, 2.0f / side, 0.0f, 0.0f,
                                  0.0f, 0.0f, 1.0f / range, 0.0f,
                                  0.0f, 0.0f, -nearPlane / range, 1.0f};
    view = scene::makeView(worldToView, projection, eye, nearPlane, farPlane, true);

    // The same mapping for the shader: u = 0.5 + x / side, v = 0.5 - y / side (Vulkan's rows run down
    // from D3D's clip y of 1), depth = 1 - (along - near) / range (reverse-Z).
    const float cx = dot3(centre, right);
    const float cy = dot3(centre, up);
    out.toShadow[0] = {right[0] / side, right[1] / side, right[2] / side, 0.5f - cx / side};
    out.toShadow[1] = {-up[0] / side, -up[1] / side, -up[2] / side, 0.5f + cy / side};
    const float eyeAlong = dot3(eye, forward);
    out.toShadow[2] = {-forward[0] / range, -forward[1] / range, -forward[2] / range,
                       1.0f + (eyeAlong + nearPlane) / range};
    out.params = {texel, range, float(size), radius};
}

} // namespace

void setQuality(Quality quality)
{
    readSettings();
    state().quality = quality;
}

Quality quality()
{
    readSettings();
    return state().quality;
}

void beginFrame(const scene::View& camera, const float sun[3], gpu::ShadowFrame& out)
{
    State& s = state();
    readSettings();
    out = gpu::ShadowFrame{};
    const Setting& setting = kSettings[static_cast<int>(s.quality)];
    gfx::Device* const device = bridge::device();
    float forward[3] = {sun[0], sun[1], sun[2]};
    // A perspective camera only: the cascades are fitted to its frustum.
    const bool perspective = camera.projection[11] != 0.0f && camera.projection[0] != 0.0f &&
                             camera.projection[5] != 0.0f;
    if (!device || setting.cascades == 0 || !normalise3(forward) || !perspective || !prepareTarget(*device, setting))
    {
        depthview::set(nullptr, 0);
        return;
    }

    // The sun's basis: across it `right` and `up`, which do not turn with the camera.
    float worldUp[3] = {0.0f, 1.0f, 0.0f};
    if (std::fabs(forward[1]) > 0.99f)
    {
        worldUp[1] = 0.0f;
        worldUp[2] = 1.0f;
    }
    float right[3], up[3];
    cross3(worldUp, forward, right);
    normalise3(right);
    cross3(forward, right, up);

    // The camera's axis and the frustum's spread: a point at depth z of the view lies within
    // z * tan of the axis at the corners.
    const float* m = camera.worldToView;
    float axis[3] = {m[2], m[6], m[10]};
    normalise3(axis);
    const float tanX = 1.0f / std::fabs(camera.projection[0]);
    const float tanY = 1.0f / std::fabs(camera.projection[5]);
    const float k2 = tanX * tanX + tanY * tanY;

    const uint32_t count = setting.cascades;
    const float nearest = std::max(camera.nearPlane, 0.01f);
    const float reach = camera.range > nearest ? std::min(setting.reach, camera.range) : setting.reach;
    // Every cascade reaches up the sun at least the camera's range, and far enough that the highest
    // ground (with what stands on it) is inside it: casters beyond its near plane would be clipped,
    // and a mountain's shadow would end at a line that moves with the camera.
    const float basePullback = std::min(std::max(camera.range, reach), kMaxPullback);
    float groundTop = 0.0f;
    const bool hasGround = highestGround(groundTop);
    const float sunUp = -forward[1];  // the height gained per metre up the sun
    float splits[gpu::kShadowMaxCascades + 1];
    splits[0] = nearest;
    const float start = std::min(kSplitStart, reach);
    for (uint32_t i = 1; i <= count; ++i)
    {
        const float t = float(i) / float(count);
        const float logarithmic = start * std::pow(reach / start, t);
        const float even = nearest + (reach - nearest) * t;
        splits[i] = s.splitShare * logarithmic + (1.0f - s.splitShare) * even;
    }
    splits[count] = reach;

    depthview::ViewDesc views[gpu::kShadowMaxCascades];
    for (uint32_t i = 0; i < count; ++i)
    {
        // The slice's bounding sphere: its centre on the axis where the near and far corners are
        // equally far, or at the far cap's centre when that is nearer.
        const float a = splits[i];
        const float b = splits[i + 1];
        const float zc = std::min(0.5f * (a + b) * (1.0f + k2), b);
        float radius = std::sqrt((b - zc) * (b - zc) + b * b * k2);
        radius = std::ceil(radius / kRadiusStep) * kRadiusStep;
        const float centre[3] = {camera.position[0] + axis[0] * zc, camera.position[1] + axis[1] * zc,
                                 camera.position[2] + axis[2] * zc};
        float pullback = basePullback;
        if (hasGround && sunUp > 1e-3f)
        {
            // A receiver in the sphere stands no lower than its bottom and no further up the sun
            // than its radius, which `back` (fitCascade) already adds.
            const float climb = groundTop + kCasterHeight - (centre[1] - radius);
            pullback = std::max(pullback, climb / sunUp);
        }
        pullback = std::min(std::ceil(pullback / kPullbackStep) * kPullbackStep, kMaxPullback);
        depthview::ViewDesc& d = views[i];
        fitCascade(centre, radius, right, up, forward, setting.size, pullback, d.scene.view, out.cascades[i]);
        d.scene.castersOnly = true;
        d.target = s.target;
        d.layer = i;
        d.name = kPassNames[i];
    }
    depthview::set(views, count);

    out.refs = {device->descriptor(s.target), s.compareSampler, s.pointSampler,
                s.debug ? gpu::kShadowDebugCascades : 0u};
    // The handover is dithered only where a temporal resolve averages enough frames to hide it (SMAA
    // T2x's two do not).
    out.counts = {count, aa::ditherPhases() >= 8 ? 1u : 0u, 0, 0};
    out.shape = {reach, std::min(kFarBand, reach * 0.25f), std::tan(kSunRadius), kEdgeBand};
    out.filter = {kNormalOffset, kSearchDistance, kMinFilter, kMaxFilter};
    if (!s.logged)
    {
        s.logged = true;
        std::fprintf(stderr, "[rend-vk] shadows: splits");
        for (uint32_t i = 0; i <= count; ++i)
            std::fprintf(stderr, " %.1f", splits[i]);
        std::fprintf(stderr, " m; texels");
        for (uint32_t i = 0; i < count; ++i)
            std::fprintf(stderr, " %.3f", out.cascades[i].params.x);
        std::fprintf(stderr, " m; depth");
        for (uint32_t i = 0; i < count; ++i)
            std::fprintf(stderr, " %.0f", out.cascades[i].params.y);
        std::fprintf(stderr, " m; ground top %.0f m (logged once)\n", groundTop);
        std::fflush(stderr);
    }
}

void release()
{
    State& s = state();
    if (gfx::Device* const device = bridge::device())
        device->destroy(s.target);
    s.target = gfx::Texture();
    s.targetSize = s.targetLayers = 0;
    s.compareSampler = s.pointSampler = 0;
}

} // namespace shadow
} // namespace rendvk
