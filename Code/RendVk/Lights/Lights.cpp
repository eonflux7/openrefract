// rend-rewrite M6.7: point and spot lights; see Lights.h.
#include "Lights.h"

#include "../D3D9Off/Bridge.h"
#include "../Froxel/Froxel.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace rendvk {
namespace lights {

namespace {

// What a quality does.
struct Setting
{
    bool runtime;          // lists lights at all
    uint32_t face;         // a face's side, texels, without the guard band
    uint32_t atlasWidth;   // the cached atlas
    uint32_t atlasHeight;
    float effectDistance;  // how far lights that are not baked fallbacks are listed; below 0 the range
    uint32_t liveFaces;    // live slots a frame
    uint32_t firstDraws;   // cached faces drawn a frame
};

constexpr Setting kSettings[] = {
    {false, 0, 0, 0, 0.0f, 0, 0},              // low
    {true, 64, 2048, 2048, 100.0f, 8, 12},     // medium
    {true, 128, 4096, 2048, 200.0f, 24, 24},   // high
    {true, 128, 4096, 4096, -1.0f, 48, 36},    // ultra
};

// The baked fallback: the distance from the camera within which those lights light at runtime, and
// the band before it over which they fade into the baked light, metres.
constexpr float kFadeDistance = 100.0f;
constexpr float kFadeBand = 10.0f;
// How near a light with a cached shadow comes before its faces are drawn, metres.
constexpr float kRingDistance = 120.0f;
// The first draws a camera cut may take at once.
constexpr uint32_t kCutDraws = 256;
// The near plane of a light's faces, metres.
constexpr float kNearPlane = 0.05f;
// The normal offset, in texels at the receiver.
constexpr float kNormalOffset = 1.0f;
constexpr uint32_t kNone = 0xFFFFFFFFu;

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    std::fputs("[rend-vk] lights: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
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

float distance3(const float* a, const float* b)
{
    const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    return std::sqrt(dot3(d, d));
}

// One face's view: its clip rows (gpu::LocalFace::toClip) and its six world planes.
struct FaceView
{
    float toClip[4][4];
    float planes[6][4];
};

// The view from `position` along `forward` with the tangent of its half angle `tanHalf`, from the near
// plane to `range`.
FaceView faceView(const float* position, const float* forwardIn, float tanHalf, float range)
{
    float forward[3] = {forwardIn[0], forwardIn[1], forwardIn[2]};
    normalise3(forward);
    float up[3] = {0.0f, 1.0f, 0.0f};
    if (std::fabs(forward[1]) > 0.99f)
    {
        up[1] = 0.0f;
        up[2] = 1.0f;
    }
    float right[3], upOrtho[3];
    cross3(up, forward, right);
    normalise3(right);
    cross3(forward, right, upOrtho);
    const float n = kNearPlane;
    const float F = std::max(range, n * 2.0f);
    const float A = n * F / (F - n);
    const float B = -n / (F - n);
    FaceView v;
    for (int i = 0; i < 3; ++i)
    {
        v.toClip[0][i] = right[i] / tanHalf;
        v.toClip[1][i] = -upOrtho[i] / tanHalf;  // Vulkan's clip y runs down
        v.toClip[2][i] = B * forward[i];
        v.toClip[3][i] = forward[i];
    }
    v.toClip[0][3] = -dot3(right, position) / tanHalf;
    v.toClip[1][3] = dot3(upOrtho, position) / tanHalf;
    v.toClip[2][3] = A - B * dot3(forward, position);
    v.toClip[3][3] = -dot3(forward, position);
    // w + x, w - x, w + y, w - y, w - z (depth within 1), z (depth above 0).
    for (int i = 0; i < 4; ++i)
    {
        v.planes[0][i] = v.toClip[3][i] + v.toClip[0][i];
        v.planes[1][i] = v.toClip[3][i] - v.toClip[0][i];
        v.planes[2][i] = v.toClip[3][i] + v.toClip[1][i];
        v.planes[3][i] = v.toClip[3][i] - v.toClip[1][i];
        v.planes[4][i] = v.toClip[3][i] - v.toClip[2][i];
        v.planes[5][i] = v.toClip[2][i];
    }
    return v;
}

// Whether the sphere at `centre` of `radius` touches the view's frustum (not exact at the corners).
bool touches(const float planes[6][4], const float* centre, float radius)
{
    for (int i = 0; i < 6; ++i)
    {
        const float length = std::sqrt(dot3(planes[i], planes[i]));
        if (dot3(planes[i], centre) + planes[i][3] < -radius * length)
            return false;
    }
    return true;
}

const float kAxes[6][3] = {{1.0f, 0.0f, 0.0f},  {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                           {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f},  {0.0f, 0.0f, -1.0f}};

// A light the cache follows from frame to frame.
struct Tracked
{
    Desc desc;
    uint32_t faces = 0;           // 1 or 6
    uint32_t slots[6] = {kNone, kNone, kNone, kNone, kNone, kNone};  // in the cached atlas
    uint8_t drawn = 0;            // faces whose slot holds its settled casters
    uint8_t dirty = 0;            // drawn faces to draw again
    uint64_t seen = 0;            // the frame it was last submitted in
    FaceView views[6];
    float tanHalf = 1.0f;
    float viewRange = 0.0f;       // the far plane its views were made with
};

// Shaders/lightatlas.slang, Push.
struct AtlasPush
{
    uint32_t source;  // the cached atlas (bindless 2D)
    uint32_t pad0;
    float sourceX, sourceY;  // the slot copied, texels
    float targetX, targetY;  // where it goes, texels
    float side;              // the slot's side, texels
    float targetWidth, targetHeight;  // the target's size, pixels
    float insetX, insetY, insetSide;  // the debug inset, pixels
    float sourceWidth, sourceHeight;
    uint32_t live;   // the live atlas, for the inset (0 none)
    float liveWidth;
    float liveHeight;
    uint32_t pad1[3];
};
static_assert(sizeof(AtlasPush) == 80, "AtlasPush matches lightatlas.slang");

// Shaders/locallightcheck.slang, MeasurePush.
struct MeasurePush
{
    uint32_t requests;
    uint32_t requestsOffset;
    uint32_t count;
    uint32_t out;
};

// A measurement (measure): queued, dispatched, then read back.
struct Measurement
{
    Desc light;
    float distance;
    std::string label;
    float expected;
};
constexpr uint32_t kMeasureBatch = 16;
constexpr uint32_t kMeasureRing = 4;

// A face drawn this frame: the light's tracked entry or frame slot, the face, its target and slot.
struct DrawFace
{
    uint32_t light;   // index in State::listed
    uint32_t face;
    uint32_t target;  // 0 cached, 1 live
    uint32_t slot;
    gpuscene::LocalMode mode;
};

// A light of the frame's list.
struct Listed
{
    Desc desc;
    Tracked* tracked = nullptr;  // for a cached shadow
    bool cacheReady = false;     // every face of its cache drawn
    float distance = 0.0f;
    uint32_t faces = 0;          // its shadow's faces; 0 unshadowed
    uint32_t live[6] = {kNone, kNone, kNone, kNone, kNone, kNone};  // live slots this frame
    FaceView views[6];
    float tanHalf = 1.0f;
    uint8_t movers = 0;          // faces a mover touches
};

struct State
{
    Quality quality = Quality::high;
    bool settingsRead = false;
    bool debugAtlas = false;
    bool debugCells = false;
    bool shadows = true;  // BF2_REND_VK_LIGHTS_SHADOWS=off: every light unshadowed (a check)
    std::vector<Desc> submitted;
    std::unordered_map<uint64_t, Tracked> tracked;
    std::vector<uint32_t> freeSlots;
    uint32_t slotSide = 0;  // the face plus its guard band
    uint32_t columns = 0;   // of the cached atlas
    uint32_t liveColumns = 0;
    gfx::Texture atlas;
    gfx::Texture liveAtlas;
    uint32_t atlasWidth = 0, atlasHeight = 0, liveWidth = 0, liveHeight = 0;
    uint32_t compareSampler = 0;
    uint32_t pointSampler = 0;
    gfx::Pipeline copyPipeline;
    gfx::Pipeline insetPipeline;
    froxel::List list;
    uint64_t frame = 0;
    uint64_t lastReset = 0;

    // The measurements: queued, and each ring slot's batch with the frame it was dispatched in.
    std::vector<Measurement> measureQueue;
    std::vector<Measurement> measureBatch[kMeasureRing];
    uint64_t measureFrame[kMeasureRing] = {};
    gfx::Buffer measureOut;
    gfx::Buffer measureReadback[kMeasureRing];
    gfx::Pipeline measurePipeline;

    // The frame's.
    std::vector<Listed> listed;
    std::vector<DrawFace> draws;
    gfx::TransientAllocation block;  // the lights, the shading faces, the draw faces, the bounds, the count
    uint64_t drawFacesOffset = 0;
    uint64_t boundsOffset = 0;
    uint64_t countOffset = 0;
    uint32_t listedCount = 0;
    uint32_t cachedDraws = 0;
    uint32_t liveDraws = 0;
    scene::View camera;
    bool logged = false;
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
    if (const char* q = std::getenv("BF2_REND_VK_LIGHTS"))
    {
        if (!std::strcmp(q, "low") || !std::strcmp(q, "0"))
            s.quality = Quality::low;
        else if (!std::strcmp(q, "medium") || !std::strcmp(q, "1"))
            s.quality = Quality::medium;
        else if (!std::strcmp(q, "ultra") || !std::strcmp(q, "3"))
            s.quality = Quality::ultra;
        else
            s.quality = Quality::high;
    }
    if (const char* v = std::getenv("BF2_REND_VK_LIGHTS_SHADOWS"))
        s.shadows = std::strcmp(v, "off") != 0 && std::strcmp(v, "0") != 0;
    if (const char* d = std::getenv("BF2_REND_VK_LIGHTS_DEBUG"))
    {
        s.debugAtlas = std::strstr(d, "atlas") != nullptr;
        s.debugCells = std::strstr(d, "cells") != nullptr;
    }
}

const Setting& setting()
{
    return kSettings[static_cast<int>(state().quality)];
}

// Frees the cached slots of a tracked light.
void freeSlots(Tracked& t)
{
    State& s = state();
    for (uint32_t& slot : t.slots)
    {
        if (slot != kNone)
            s.freeSlots.push_back(slot);
        slot = kNone;
    }
    t.drawn = t.dirty = 0;
}

// Forgets every cache (a new atlas, a release).
void forgetCaches()
{
    State& s = state();
    s.tracked.clear();
    s.freeSlots.clear();
    if (s.columns)
    {
        const uint32_t rows = s.atlasHeight / s.slotSide;
        for (uint32_t i = s.columns * rows; i > 0; --i)
            s.freeSlots.push_back(i - 1);
    }
}

// Makes the atlases and samplers for the setting; false when one cannot be made.
bool prepareAtlases(gfx::Device& device, const Setting& st)
{
    State& s = state();
    if (!s.compareSampler)
    {
        gfx::SamplerDesc compare;
        compare.addressU = compare.addressV = compare.addressW = gfx::AddressMode::clamp;
        compare.mipFilter = gfx::MipFilter::none;
        compare.compare = true;
        compare.compareOp = gfx::CompareOp::greaterEqual;
        s.compareSampler = device.sampler(compare);
        gfx::SamplerDesc point;
        point.magFilter = point.minFilter = gfx::Filter::nearest;
        point.mipFilter = gfx::MipFilter::none;
        point.addressU = point.addressV = point.addressW = gfx::AddressMode::clamp;
        s.pointSampler = device.sampler(point);
    }
    const uint32_t guard = std::max<uint32_t>(st.face / 16, 2);
    const uint32_t side = st.face + 2 * guard;
    const uint32_t liveColumns = std::min<uint32_t>(st.liveFaces, 8);
    const uint32_t liveRows = (st.liveFaces + liveColumns - 1) / liveColumns;
    if (s.atlas && s.liveAtlas && s.slotSide == side && s.atlasWidth == st.atlasWidth &&
        s.atlasHeight == st.atlasHeight && s.liveWidth == liveColumns * side && s.liveHeight == liveRows * side)
        return true;
    device.destroy(s.atlas);
    device.destroy(s.liveAtlas);
    gfx::TextureDesc td;
    td.format = scene::kDepthViewFormat;
    td.usage = gfx::TextureUsage::depthTarget | gfx::TextureUsage::sampled;
    td.width = st.atlasWidth;
    td.height = st.atlasHeight;
    td.name = "light atlas";
    s.atlas = device.createTexture(td);
    td.width = liveColumns * side;
    td.height = liveRows * side;
    td.name = "light live atlas";
    s.liveAtlas = device.createTexture(td);
    s.slotSide = side;
    s.atlasWidth = st.atlasWidth;
    s.atlasHeight = st.atlasHeight;
    s.liveWidth = td.width;
    s.liveHeight = td.height;
    s.columns = st.atlasWidth / side;
    s.liveColumns = liveColumns;
    forgetCaches();
    if (!s.atlas || !s.liveAtlas)
        return false;  // logged by the graphics layer
    const uint32_t slots = s.columns * (st.atlasHeight / side);
    logf("atlas %ux%u (%u slots of %u texels, %u guard; %.0f MB), live %ux%u (%u slots, %.1f MB)", st.atlasWidth,
         st.atlasHeight, slots, side, guard, double(st.atlasWidth) * st.atlasHeight * 4.0 / (1024.0 * 1024.0),
         s.liveWidth, s.liveHeight, st.liveFaces, double(s.liveWidth) * s.liveHeight * 4.0 / (1024.0 * 1024.0));
    return true;
}

// The slot's texture coordinates for a face's normalised x, y (gpu::LocalFace::slot), and its corner
// in texels.
gpu::float4 slotTransform(uint32_t slot, uint32_t columns, uint32_t side, uint32_t width, uint32_t height,
                          float* cornerX = nullptr, float* cornerY = nullptr)
{
    const float x = float((slot % columns) * side);
    const float y = float((slot / columns) * side);
    if (cornerX)
        *cornerX = x;
    if (cornerY)
        *cornerY = y;
    const float half = 0.5f * float(side);
    return {half / float(width), half / float(height), (x + half) / float(width), (y + half) / float(height)};
}

// The faces of a light: their views for `tanHalf`.
void buildViews(const Desc& d, uint32_t faces, float tanHalf, FaceView* views)
{
    if (faces == 1)
        views[0] = faceView(d.position, d.direction, tanHalf, d.range);
    else
        for (uint32_t f = 0; f < 6; ++f)
            views[f] = faceView(d.position, kAxes[f], tanHalf, d.range);
}

// A light's faces and the tangent of their half angle, the guard band included.
uint32_t faceCount(const Desc& d)
{
    return d.spot && d.outerAngle <= 0.7854f ? 1u : 6u;
}

float tanHalfOf(const Desc& d, uint32_t faces, const Setting& st)
{
    const uint32_t guard = std::max<uint32_t>(st.face / 16, 2);
    const float grow = 1.0f + 2.0f * float(guard) / float(st.face);
    const float half = faces == 1 ? std::tan(std::min(std::max(d.outerAngle, 0.05f), 0.7854f)) : 1.0f;
    return half * grow;
}

// Whether the faces of `a`, made out to `viewRange`, still hold `b` (a moved or grown light's cache is
// drawn again; one that only shrinks, as a fading effect does, keeps it).
bool samePlace(const Desc& a, float viewRange, const Desc& b)
{
    return distance3(a.position, b.position) < 1e-3f && b.range <= viewRange + 1e-3f && a.spot == b.spot &&
           (!a.spot || (dot3(a.direction, b.direction) > 0.9999f && std::fabs(a.outerAngle - b.outerAngle) < 1e-4f));
}

} // namespace

void setQuality(Quality q)
{
    readSettings();
    state().quality = q;
}

Quality quality()
{
    readSettings();
    return state().quality;
}

void submit(const Desc* lights, uint32_t count)
{
    State& s = state();
    s.submitted.assign(lights, lights + (lights ? count : 0));
}

uint32_t listedCount()
{
    return state().listedCount;
}

void beginFrame(const scene::View& camera, uint32_t width, uint32_t height, const float cell[4][4],
                const float depthRow[4], const froxel::gpu::FroxelGrid& grid, gpu::LocalLightFrame& out)
{
    State& s = state();
    readSettings();
    ++s.frame;
    out = gpu::LocalLightFrame{};
    // Measurements dispatched kMeasureRing frames ago are read back and logged.
    if (gfx::Device* const device = bridge::device())
    {
        const uint32_t ring = static_cast<uint32_t>(s.frame % kMeasureRing);
        if (s.measureFrame[ring] && !s.measureBatch[ring].empty())
            if (const float* values = static_cast<const float*>(device->mapped(s.measureReadback[ring])))
                for (size_t i = 0; i < s.measureBatch[ring].size(); ++i)
                {
                    const Measurement& m = s.measureBatch[ring][i];
                    const float measured = values[i * 4 + 1];
                    logf("measured %s: %.0f cd/m2 at %.2f m (range %.2f), retail %.0f, ratio %.4f", m.label.c_str(),
                         measured, m.distance, m.light.range, m.expected,
                         m.expected > 0.0f ? measured / m.expected : 0.0f);
                }
        s.measureBatch[ring].clear();
        s.measureFrame[ring] = 0;
    }
    s.listed.clear();
    s.draws.clear();
    s.listedCount = s.cachedDraws = s.liveDraws = 0;
    s.block = gfx::TransientAllocation();
    s.camera = camera;
    gpuscene::setLocalViews(nullptr, 0, nullptr, 0);
    const Setting& st = setting();
    gfx::Device* const device = bridge::device();
    // The caster changes are taken every frame, so none piles up while nothing listens.
    std::vector<gpuscene::Sphere> changes;
    gpuscene::takeCasterChanges(changes);
    if (!device || !st.runtime || !prepareAtlases(*device, st))
    {
        if (!st.runtime && !s.tracked.empty())
            forgetCaches();
        return;
    }
    const uint32_t side = s.slotSide;

    // The tracked lights not submitted any more give their slots back; the submitted ones are found.
    float planes[6][4];
    scene::viewPlanes(camera, planes);
    std::vector<Listed> candidates;
    candidates.reserve(s.submitted.size());
    for (const Desc& d : s.submitted)
    {
        if (d.range <= 0.0f || (d.intensity[0] <= 0.0f && d.intensity[1] <= 0.0f && d.intensity[2] <= 0.0f))
            continue;
        Listed l;
        l.desc = d;
        l.distance = distance3(d.position, camera.position);
        l.faces = d.shadow == Shadow::none || !s.shadows ? 0u : faceCount(d);
        l.tanHalf = tanHalfOf(d, std::max(l.faces, 1u), st);
        if (d.shadow == Shadow::cached && s.shadows)
        {
            Tracked& t = s.tracked[d.key];
            if (t.seen != 0 && t.faces != l.faces)
                freeSlots(t);
            if (t.seen == 0 || !samePlace(t.desc, t.viewRange, d) || t.faces != l.faces)
            {
                // New, or moved: its faces are drawn afresh.
                t.dirty = t.drawn;
                t.faces = l.faces;
                t.tanHalf = l.tanHalf;
                t.viewRange = d.range;
                buildViews(d, l.faces, l.tanHalf, t.views);
            }
            t.desc = d;
            t.seen = s.frame;
            l.tracked = &t;
        }
        candidates.push_back(l);
    }
    for (auto it = s.tracked.begin(); it != s.tracked.end();)
    {
        if (it->second.seen != s.frame)
        {
            freeSlots(it->second);
            it = s.tracked.erase(it);
        }
        else
            ++it;
    }
    // Every pointer into the map is taken again now that nothing more is erased or added.
    for (Listed& l : candidates)
        if (l.desc.shadow == Shadow::cached)
            l.tracked = &s.tracked[l.desc.key];

    // Cached slots: the lights within the ring keep or take theirs, nearest first; the others give
    // theirs back.
    std::sort(candidates.begin(), candidates.end(),
              [](const Listed& a, const Listed& b) { return a.distance < b.distance; });
    for (Listed& l : candidates)
    {
        Tracked* const t = l.tracked;
        if (!t)
            continue;
        const bool inRing = l.distance - l.desc.range <= kRingDistance;
        if (!inRing)
        {
            freeSlots(*t);
            continue;
        }
        for (uint32_t f = 0; f < t->faces; ++f)
            if (t->slots[f] == kNone && !s.freeSlots.empty())
            {
                t->slots[f] = s.freeSlots.back();
                s.freeSlots.pop_back();
            }
    }

    // A recent frame's local views overflowed their bins: every cached face is drawn again.
    if (gpuscene::localDropped() > 0 && s.frame > s.lastReset + 4)
    {
        s.lastReset = s.frame;
        logf("%u local draws dropped in a recent frame; the cached faces are drawn again", gpuscene::localDropped());
        for (auto& entry : s.tracked)
            entry.second.dirty = entry.second.drawn;
    }
    // The caster changes: the drawn faces each touches are drawn again.
    for (const gpuscene::Sphere& c : changes)
        for (auto& entry : s.tracked)
        {
            Tracked& t = entry.second;
            if (!t.drawn || distance3(c.centre, t.desc.position) > c.radius + t.desc.range)
                continue;
            for (uint32_t f = 0; f < t.faces; ++f)
                if ((t.drawn & (1u << f)) && touches(t.views[f].planes, c.centre, c.radius))
                    t.dirty |= uint8_t(1u << f);
        }

    // The first draws, nearest first, within the budget (a camera cut draws the whole ring).
    uint32_t firstBudget = scene::hasPreviousFrame() ? st.firstDraws : kCutDraws;
    std::vector<DrawFace> cachedDraws;
    for (uint32_t i = 0; i < candidates.size() && firstBudget > 0; ++i)
    {
        Tracked* const t = candidates[i].tracked;
        if (!t)
            continue;
        for (uint32_t f = 0; f < t->faces && firstBudget > 0; ++f)
        {
            const uint8_t bit = uint8_t(1u << f);
            if (t->slots[f] == kNone || ((t->drawn & bit) && !(t->dirty & bit)))
                continue;
            cachedDraws.push_back(DrawFace{i, f, 0, t->slots[f], gpuscene::LocalMode::settled});
            t->drawn |= bit;
            t->dirty &= uint8_t(~bit);
            --firstBudget;
        }
    }

    // The list: lights near enough, whose sphere meets the view; a cached light only once its faces
    // are all drawn (a baked fallback; an effect light lights unshadowed until then).
    std::vector<uint32_t> order;
    for (uint32_t i = 0; i < candidates.size(); ++i)
    {
        Listed& l = candidates[i];
        const float reach = l.distance - l.desc.range;
        if (l.desc.bakedFallback ? reach > kFadeDistance
                                 : (st.effectDistance >= 0.0f ? reach > st.effectDistance : reach > camera.range))
            continue;
        if (!touches(planes, l.desc.position, l.desc.range))
            continue;
        if (l.tracked)
        {
            const uint8_t all = uint8_t((1u << l.tracked->faces) - 1u);
            bool slotted = true;
            for (uint32_t f = 0; f < l.tracked->faces; ++f)
                slotted = slotted && l.tracked->slots[f] != kNone;
            l.cacheReady = slotted && (l.tracked->drawn & all) == all;
            // Not ready: a baked fallback waits; another light is drawn live below if the budget
            // allows, else unshadowed.
            if (!l.cacheReady && l.desc.bakedFallback)
                continue;
        }
        order.push_back(i);
        if (order.size() >= gpu::kLocalLightCapacity)
            break;
    }

    // The movers in each listed light's faces.
    std::vector<gpuscene::Sphere> movers;
    gpuscene::movingCasters(movers);
    for (uint32_t i : order)
    {
        Listed& l = candidates[i];
        if (!l.cacheReady)
            continue;
        for (const gpuscene::Sphere& m : movers)
        {
            if (distance3(m.centre, l.desc.position) > m.radius + l.desc.range)
                continue;
            for (uint32_t f = 0; f < l.tracked->faces; ++f)
                if (touches(l.tracked->views[f].planes, m.centre, m.radius))
                    l.movers |= uint8_t(1u << f);
        }
    }

    // The live slots, by priority and then distance: a light with a live shadow (or a cached one
    // whose cache is not ready) takes all its faces or none; a cached one takes the faces movers touch.
    std::vector<uint32_t> byPriority = order;
    std::stable_sort(byPriority.begin(), byPriority.end(), [&candidates](uint32_t a, uint32_t b) {
        return candidates[a].desc.priority < candidates[b].desc.priority;
    });
    uint32_t liveBudget = st.liveFaces;
    uint32_t nextLive = 0;
    std::vector<DrawFace> liveDraws;
    for (uint32_t i : byPriority)
    {
        Listed& l = candidates[i];
        if (l.faces == 0)
            continue;
        if (!l.cacheReady)
        {
            if (liveBudget < l.faces)
            {
                l.faces = 0;  // unshadowed this frame
                continue;
            }
            buildViews(l.desc, l.faces, l.tanHalf, l.views);
            for (uint32_t f = 0; f < l.faces; ++f)
            {
                l.live[f] = nextLive++;
                liveDraws.push_back(DrawFace{i, f, 1, l.live[f], gpuscene::LocalMode::all});
            }
            liveBudget -= l.faces;
            continue;
        }
        for (uint32_t f = 0; f < l.faces && liveBudget > 0; ++f)
            if (l.movers & (1u << f))
            {
                l.live[f] = nextLive++;
                liveDraws.push_back(DrawFace{i, f, 1, l.live[f], gpuscene::LocalMode::movers});
                --liveBudget;
            }
    }

    // The block: the lights, the shading faces, the draw faces, the bounds and the count.
    const uint32_t listedCount = static_cast<uint32_t>(order.size());
    uint32_t shadingFaces = 0;
    for (uint32_t i : order)
        shadingFaces += candidates[i].faces;
    const uint32_t drawCount = static_cast<uint32_t>(cachedDraws.size() + liveDraws.size());
    const uint64_t facesBytes = uint64_t(shadingFaces) * sizeof(gpu::LocalFace);
    s.drawFacesOffset = gpu::kLocalFacesBytes + facesBytes;
    s.boundsOffset = (s.drawFacesOffset + uint64_t(drawCount) * sizeof(gpu::LocalFace) + 255) & ~uint64_t(255);
    s.countOffset = s.boundsOffset + uint64_t(listedCount) * sizeof(froxel::gpu::FroxelBounds);
    s.block = device->transient(s.countOffset + 16, 256);
    if (!s.block || !s.list.reserve(gpu::kLocalLightCapacity, "light grid"))
        return;  // logged by the graphics layer
    char* const base = static_cast<char*>(s.block.data);
    gpu::LocalLight* const records = reinterpret_cast<gpu::LocalLight*>(base);
    gpu::LocalFace* const faces = reinterpret_cast<gpu::LocalFace*>(base + gpu::kLocalFacesBytes);
    gpu::LocalFace* const drawFaces = reinterpret_cast<gpu::LocalFace*>(base + s.drawFacesOffset);
    froxel::gpu::FroxelBounds* const bounds = reinterpret_cast<froxel::gpu::FroxelBounds*>(base + s.boundsOffset);

    auto faceRecord = [&](const FaceView& v, float tanHalf, float range, uint32_t target, uint32_t slot) {
        gpu::LocalFace r{};
        for (int j = 0; j < 4; ++j)
            r.toClip[j] = {v.toClip[j][0], v.toClip[j][1], v.toClip[j][2], v.toClip[j][3]};
        if (target == 0)
            r.slot = slotTransform(slot, s.columns, side, s.atlasWidth, s.atlasHeight);
        else
            r.slot = slotTransform(slot, s.liveColumns, side, s.liveWidth, s.liveHeight);
        r.params = {kNearPlane, std::max(range, kNearPlane * 2.0f), tanHalf, float(side)};
        r.refs = {target, 0, 0, 0};
        return r;
    };

    std::vector<uint32_t> listedIndex(candidates.size(), kNone);
    uint32_t nextFace = 0;
    for (uint32_t k = 0; k < listedCount; ++k)
    {
        const uint32_t i = order[k];
        Listed& l = candidates[i];
        listedIndex[i] = k;
        const Desc& d = l.desc;
        gpu::LocalLight& r = records[k];
        r.position = {d.position[0], d.position[1], d.position[2], d.range};
        static const float gain = [] {
            const char* v = std::getenv("BF2_REND_VK_LIGHTS_GAIN");
            return v ? float(std::atof(v)) : 1.0f;
        }();
        r.intensity = {d.intensity[0] * gain, d.intensity[1] * gain, d.intensity[2] * gain,
                       std::max(d.sourceRadius, 0.001f)};
        float axis[3] = {d.direction[0], d.direction[1], d.direction[2]};
        normalise3(axis);
        const float cosOuter = std::cos(std::max(d.outerAngle, 1e-3f));
        const float cosInner = std::cos(std::min(std::max(d.innerAngle, 0.0f), std::max(d.outerAngle, 1e-3f) - 1e-3f));
        r.spot = {axis[0], axis[1], axis[2], d.spot ? cosOuter : -2.0f};
        uint32_t inner;
        const float innerValue = d.spot ? cosInner : -1.0f;
        std::memcpy(&inner, &innerValue, sizeof(inner));
        r.shape = {inner, (d.bakedFallback ? gpu::kLocalLightBakedFallback : 0u) | (d.spot ? gpu::kLocalLightSpot : 0u),
                   nextFace, l.faces};
        for (uint32_t f = 0; f < l.faces; ++f)
        {
            const FaceView& v = l.cacheReady ? l.tracked->views[f] : l.views[f];
            const float farPlane = l.cacheReady ? l.tracked->viewRange : d.range;
            faces[nextFace + f] = l.live[f] != kNone ? faceRecord(v, l.tanHalf, farPlane, 1, l.live[f])
                                                     : faceRecord(v, l.tanHalf, farPlane, 0, l.tracked->slots[f]);
        }
        nextFace += l.faces;
        froxel::gpu::FroxelBounds& b = bounds[k];
        b.centre = {d.position[0], d.position[1], d.position[2], 0.0f};
        b.axisX = {d.range, 0.0f, 0.0f, 0.0f};
        b.axisY = {0.0f, d.range, 0.0f, 0.0f};
        b.axisZ = {0.0f, 0.0f, d.range, 0.0f};
    }
    std::memset(base + s.countOffset, 0, 16);
    std::memcpy(base + s.countOffset, &listedCount, sizeof(listedCount));

    // The local views, grouped by light: the cached draws first, then the live ones.
    std::vector<DrawFace> all = cachedDraws;
    all.insert(all.end(), liveDraws.begin(), liveDraws.end());
    std::stable_sort(all.begin(), all.end(), [](const DrawFace& a, const DrawFace& b) { return a.light < b.light; });
    std::vector<gpuscene::LocalLight> sceneLights;
    std::vector<gpuscene::LocalFace> sceneFaces;
    sceneFaces.reserve(all.size());
    for (uint32_t k = 0; k < all.size(); ++k)
    {
        const DrawFace& df = all[k];
        const Listed& l = candidates[df.light];
        const bool tracked = df.target == 0 || l.cacheReady;
        const FaceView& v = tracked ? l.tracked->views[df.face] : l.views[df.face];
        const float farPlane = tracked ? l.tracked->viewRange : l.desc.range;
        if (sceneLights.empty() || k == 0 || all[k - 1].light != df.light)
        {
            gpuscene::LocalLight sl;
            std::memcpy(sl.position, l.desc.position, sizeof(sl.position));
            sl.range = farPlane;
            sl.levelScale = float(side) / (2.0f * l.tanHalf);
            sl.firstFace = k;
            sl.faceCount = 0;
            for (uint32_t e = 0; e < gpuscene::kLocalExcluded; ++e)
                sl.excluded[e] = l.desc.excluded[e];
            sceneLights.push_back(sl);
        }
        ++sceneLights.back().faceCount;
        gpuscene::LocalFace sf;
        std::memcpy(sf.planes, v.planes, sizeof(sf.planes));
        sf.target = df.target;
        sf.mode = df.mode;
        sceneFaces.push_back(sf);
        drawFaces[k] = faceRecord(v, l.tanHalf, farPlane, df.target, df.slot);
    }
    gpuscene::setLocalViews(sceneLights.data(), static_cast<uint32_t>(sceneLights.size()), sceneFaces.data(),
                            static_cast<uint32_t>(sceneFaces.size()));
    s.draws = all;
    s.listed = candidates;
    s.listedCount = listedCount;
    s.cachedDraws = static_cast<uint32_t>(cachedDraws.size());
    s.liveDraws = static_cast<uint32_t>(liveDraws.size());

    // The frame block.
    for (int j = 0; j < 4; ++j)
        out.cellFromWorld[j] = {cell[j][0], cell[j][1], cell[j][2], cell[j][3]};
    out.depthRow = {depthRow[0], depthRow[1], depthRow[2], depthRow[3]};
    out.camera = {camera.position[0], camera.position[1], camera.position[2], float(width)};
    out.grid = grid;
    if (listedCount > 0)
        out.list = s.list.block(device->descriptor(s.block.buffer), static_cast<uint32_t>(s.block.offset + s.countOffset));
    out.refs = {device->descriptor(s.block.buffer), static_cast<uint32_t>(s.block.offset), device->descriptor(s.atlas),
                device->descriptor(s.liveAtlas)};
    float heightValue = float(height);
    uint32_t heightBits;
    std::memcpy(&heightBits, &heightValue, sizeof(heightBits));
    out.samplers = {s.compareSampler, s.pointSampler, heightBits, s.debugCells ? 1u : 0u};
    out.fade = {kFadeDistance, kFadeBand, float(std::max<uint32_t>(st.face / 16, 2)) - 0.5f, kNormalOffset};

    uint32_t shadowed = 0;
    for (uint32_t i : order)
        shadowed += candidates[i].faces ? 1u : 0u;
    device->addCount("lights listed", listedCount);
    device->addCount("lights shadowed", shadowed);
    device->addCount("lights first draws", s.cachedDraws);
    device->addCount("lights live faces", s.liveDraws);
    device->addCount("lights movers", movers.size());
    device->addCount("lights cached", s.tracked.size());
    if (!s.logged && listedCount > 0)
    {
        s.logged = true;
        logf("first frame with lights: %u listed, %u shadowed, %u first draws, %u live faces (logged once)",
             listedCount, shadowed, s.cachedDraws, s.liveDraws);
    }
    static uint64_t dumped = 0;
    if (std::getenv("BF2_REND_VK_LIGHTS_DUMP") && s.frame >= dumped + 300)
    {
        dumped = s.frame;
        logf("dump: camera %.1f %.1f %.1f, %zu submitted, %u listed", camera.position[0], camera.position[1],
             camera.position[2], s.submitted.size(), listedCount);
        for (const Desc& d : s.submitted)
            logf("dump:   %.1f %.1f %.1f range %.2f cd %.0f %.0f %.0f baked %d shadow %d priority %u",
                 d.position[0], d.position[1], d.position[2], d.range, d.intensity[0], d.intensity[1],
                 d.intensity[2], d.bakedFallback ? 1 : 0, int(d.shadow), unsigned(d.priority));
    }
}

// Dispatches up to a batch of queued measurements into this frame's ring slot.
void dispatchMeasurements(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const uint32_t ring = static_cast<uint32_t>(s.frame % kMeasureRing);
    if (!device || s.measureQueue.empty() || !s.measurePipeline || !s.measureBatch[ring].empty())
        return;
    if (!s.measureOut)
    {
        gfx::BufferDesc bd;
        bd.size = kMeasureBatch * 16;
        bd.usage = gfx::BufferUsage::storage;
        bd.memory = gfx::Memory::gpu;
        bd.name = "light measurements";
        s.measureOut = device->createBuffer(bd);
    }
    if (!s.measureReadback[ring])
    {
        gfx::BufferDesc bd;
        bd.size = kMeasureBatch * 16;
        bd.memory = gfx::Memory::readback;
        bd.name = "light measurements readback";
        s.measureReadback[ring] = device->createBuffer(bd);
    }
    const uint32_t count = std::min<uint32_t>(static_cast<uint32_t>(s.measureQueue.size()), kMeasureBatch);
    const gfx::TransientAllocation block = device->transient(uint64_t(count) * 80, 16);
    if (!s.measureOut || !s.measureReadback[ring] || !block)
        return;
    for (uint32_t i = 0; i < count; ++i)
    {
        const Measurement& m = s.measureQueue[i];
        gpu::LocalLight r{};
        r.position = {m.light.position[0], m.light.position[1], m.light.position[2], m.light.range};
        r.intensity = {m.light.intensity[0], m.light.intensity[1], m.light.intensity[2], m.light.sourceRadius};
        r.spot = {0.0f, -1.0f, 0.0f, -2.0f};
        char* const at = static_cast<char*>(block.data) + i * 80;
        std::memcpy(at, &r, sizeof(r));
        const float row[4] = {m.distance, 0.0f, 0.0f, 0.0f};
        std::memcpy(at + 64, row, sizeof(row));
    }
    MeasurePush push{};
    push.requests = device->descriptor(block.buffer);
    push.requestsOffset = static_cast<uint32_t>(block.offset);
    push.count = count;
    push.out = device->descriptor(s.measureOut);
    cmd.dispatch(s.measurePipeline, &push, sizeof(push), 1, 1, 1, "light measure");
    cmd.copy(s.measureOut, 0, s.measureReadback[ring], 0, uint64_t(count) * 16);
    s.measureBatch[ring].assign(s.measureQueue.begin(), s.measureQueue.begin() + count);
    s.measureQueue.erase(s.measureQueue.begin(), s.measureQueue.begin() + count);
    s.measureFrame[ring] = s.frame;
}

void bin(gfx::CommandList& cmd, const scene::FrameRef& frame, const froxel::gpu::FroxelGrid& grid)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    dispatchMeasurements(cmd);
    if (!device || !s.block || s.listedCount == 0)
        return;
    const uint32_t buffer = device->descriptor(s.block.buffer);
    s.list.bin(cmd, frame, grid, buffer, static_cast<uint32_t>(s.block.offset + s.boundsOffset), buffer,
               static_cast<uint32_t>(s.block.offset + s.countOffset));
}

void draw(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || !s.block || s.draws.empty())
        return;
    const uint32_t buffer = device->descriptor(s.block.buffer);
    const uint32_t facesOffset = static_cast<uint32_t>(s.block.offset + s.drawFacesOffset);
    const uint32_t side = s.slotSide;

    // The cached faces: their slots cleared to the far plane, then the settled casters.
    if (s.cachedDraws > 0)
    {
        const scene::FrameRef frame = scene::viewFrame(s.camera, s.atlasWidth, s.atlasHeight);
        std::vector<gfx::Rect> rects;
        for (const DrawFace& df : s.draws)
            if (df.target == 0)
            {
                gfx::Rect r;
                r.x = int32_t((df.slot % s.columns) * side);
                r.y = int32_t((df.slot / s.columns) * side);
                r.width = r.height = side;
                rects.push_back(r);
            }
        gfx::PassDesc pass;
        pass.name = "light faces";
        pass.depth.texture = s.atlas;
        pass.depth.depthLoad = gfx::LoadOp::load;
        if (cmd.beginPass(pass))
        {
            gfx::ClearValues clear;
            clear.depth = true;
            clear.depthValue = 0.0f;
            cmd.clear(clear, rects.data(), static_cast<uint32_t>(rects.size()));
            gpuscene::drawLocal(cmd, 0, frame, buffer, facesOffset);
        }
        cmd.endPass();
    }
    // The live faces: the cached slot copied in where there is one, then the casters the face draws.
    if (s.liveDraws > 0)
    {
        const scene::FrameRef frame = scene::viewFrame(s.camera, s.liveWidth, s.liveHeight);
        gfx::PassDesc pass;
        pass.name = "light live faces";
        pass.depth.texture = s.liveAtlas;
        pass.depth.depthLoad = gfx::LoadOp::clear;
        pass.depth.clearDepth = 0.0f;
        if (cmd.beginPass(pass))
        {
            if (s.copyPipeline)
            {
                cmd.setPipeline(s.copyPipeline);
                for (const DrawFace& df : s.draws)
                {
                    if (df.target != 1 || df.mode != gpuscene::LocalMode::movers)
                        continue;
                    const Listed& l = s.listed[df.light];
                    if (!l.cacheReady || l.tracked->slots[df.face] == kNone)
                        continue;
                    const uint32_t from = l.tracked->slots[df.face];
                    AtlasPush p{};
                    p.source = device->descriptor(s.atlas);
                    p.sourceX = float((from % s.columns) * side);
                    p.sourceY = float((from / s.columns) * side);
                    p.targetX = float((df.slot % s.liveColumns) * side);
                    p.targetY = float((df.slot / s.liveColumns) * side);
                    p.side = float(side);
                    p.targetWidth = float(s.liveWidth);
                    p.targetHeight = float(s.liveHeight);
                    cmd.pushConstants(&p, sizeof(p));
                    cmd.draw(6);
                }
            }
            gpuscene::drawLocal(cmd, 1, frame, buffer, facesOffset);
        }
        cmd.endPass();
    }
}

void measure(const Desc& light, float distance, const char* label, float expected)
{
    state().measureQueue.push_back(Measurement{light, distance, label ? label : "?", expected});
}

void endFrame(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || !s.debugAtlas || !s.insetPipeline || !s.atlas)
        return;
    uint32_t width = 0, height = 0;
    device->swapchainExtent(width, height);
    AtlasPush p{};
    p.source = device->descriptor(s.atlas);
    p.live = device->descriptor(s.liveAtlas);
    p.targetWidth = float(width);
    p.targetHeight = float(height);
    p.insetSide = std::floor(float(height) * 0.45f);
    p.insetX = 16.0f;
    p.insetY = float(height) - p.insetSide - 16.0f;
    p.sourceWidth = float(s.atlasWidth);
    p.sourceHeight = float(s.atlasHeight);
    p.liveWidth = float(s.liveWidth);
    p.liveHeight = float(s.liveHeight);
    gfx::PassDesc pass;
    pass.name = "light atlas debug";
    pass.colourCount = 1;
    pass.colour[0].swapchain = true;
    pass.colour[0].load = gfx::LoadOp::load;
    if (cmd.beginPass(pass))
    {
        cmd.setPipeline(s.insetPipeline);
        cmd.pushConstants(&p, sizeof(p));
        cmd.draw(6);
    }
    cmd.endPass();
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    readSettings();
    if (!device)
        return;
    if (!s.copyPipeline)
    {
        gfx::PipelineDesc pd;
        pd.name = "light atlas copy";
        pd.module = "lightatlas";
        pd.vertexEntry = "copyVs";
        pd.fragmentEntry = "copyPs";
        pd.depthFormat = scene::kDepthViewFormat;
        pd.depthStencil.depthTest = true;
        pd.depthStencil.depthWrite = true;
        pd.depthStencil.depthCompare = gfx::CompareOp::always;
        s.copyPipeline = device->createPipeline(pd);
    }
    if (!s.measurePipeline)
    {
        gfx::ComputePipelineDesc cd;
        cd.module = "locallightcheck";
        cd.entry = "csMeasure";
        cd.name = "light measure";
        s.measurePipeline = device->createComputePipeline(cd);
    }
    if (s.debugAtlas && !s.insetPipeline)
    {
        gfx::PipelineDesc pd;
        pd.name = "light atlas debug";
        pd.module = "lightatlas";
        pd.vertexEntry = "insetVs";
        pd.fragmentEntry = "insetPs";
        pd.colourCount = 1;
        pd.colourFormats[0] = device->swapchainFormat();
        s.insetPipeline = device->createPipeline(pd);
    }
}

void release()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (device)
    {
        device->destroy(s.atlas);
        device->destroy(s.liveAtlas);
    }
    s.atlas = s.liveAtlas = gfx::Texture();
    s.atlasWidth = s.atlasHeight = s.liveWidth = s.liveHeight = s.slotSide = s.columns = s.liveColumns = 0;
    s.list.release();
    s.copyPipeline = s.insetPipeline = s.measurePipeline = gfx::Pipeline();
    if (device)
    {
        device->destroy(s.measureOut);
        for (gfx::Buffer& b : s.measureReadback)
            device->destroy(b);
    }
    s.measureOut = gfx::Buffer();
    for (uint32_t i = 0; i < kMeasureRing; ++i)
    {
        s.measureReadback[i] = gfx::Buffer();
        s.measureBatch[i].clear();
        s.measureFrame[i] = 0;
    }
    s.compareSampler = s.pointSampler = 0;
    s.tracked.clear();
    s.freeSlots.clear();
    s.listed.clear();
    s.draws.clear();
    s.block = gfx::TransientAllocation();
}

} // namespace lights
} // namespace rendvk
