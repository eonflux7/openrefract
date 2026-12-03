// rend-rewrite M6.8: the level's fog as the native fog; see Fog.h. Built into the renderer image,
// where retail's fog constants live. Retail layer (README, Rules). Design: docs/subsystems/renderer/ (M6.8).
//
// Retail's fog is RaCommon.fx's calcFog: at view depth d a surface keeps
// f = max((end - base d) / (end - start), w) - ((d - start) / (end - start))^3 of its colour, from the
// four FogRange coefficients (1 / (end - start), -base / (end - start), -start / (end - start),
// end / (end - start)) and FogColor's w. postProductionUpdateFog writes them each frame from the
// level's Sky.con settings, already blended to the water fog over the first 10 m below the surface,
// so this reads what retail would draw with. The conversion:
// - the depths where retail's fog has taken 50 % and 90 % (found by bisection) become the native
//   fog's extinction and start distance (fog::fitDepths): exact where the start falls after the
//   viewer, the 90 % depth alone otherwise (Songhua Stalemate, Highway Tampa);
// - the reference height, where the fit holds, is the median height of the finest heightfield region
//   (the level's own ground); above water the extinction falls by e every kScaleHeight metres above
//   it (BF2_REND_VK_FOG_HEIGHT overrides; 0 turns it off), under water it does not;
// - the colour is FogColor's, from the content's gamma space to linear, in the environment's units as
//   the sky's colours are;
// - the sun's lobe is kSunStrength of the colour's luminance at its peak (BF2_REND_VK_FOG_SUN).
// A fit is logged whenever its inputs change, with the native fog's transmittance at retail's depths
// and at the range, measured on the CPU (fog::transmittance).
#include "../../BF2/RendDX9/RendDX9Base.h"

#include "Fog.h"

#include "../Fog/Fog.h"
#include "../Heightfield/Heightfield.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace dice {
namespace hfe {
namespace dx9rend {
extern void* g_raShaderConstants;  // RenderQueues.cpp
} // namespace dx9rend
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

namespace {

namespace rend = ::dice::hfe::dx9rend;

// The fog's scale height above water, metres (owner decision, M6.8).
constexpr float kScaleHeight = 300.0f;
// The sun's lobe at its peak, as a share of the fog colour's luminance, and its sharpness.
constexpr float kSunStrength = 0.35f;
constexpr float kSunSharpness = 8.0f;

float envFloat(const char* name, float fallback)
{
    const char* v = std::getenv(name);
    return v ? static_cast<float>(std::atof(v)) : fallback;
}

float toLinear(float c)
{
    c = std::max(0.0f, std::min(1.0f, c));
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// Retail's calcFog: the share of a surface's colour kept at view depth d.
float retailKeep(const float range[4], float floor, float d)
{
    const float close = std::max(d * range[1] + range[3], floor);
    const float far = d * range[0] + range[2];
    return std::max(0.0f, std::min(1.0f, close - far * far * far));
}

// The depth at which retail's fog has taken `amount` of a surface's colour, by bisection up to the
// fog's end; the end if it never does.
float retailDepth(const float range[4], float floor, float amount)
{
    const float end = range[3] / range[0];
    float lo = 0.0f, hi = end;
    if (1.0f - retailKeep(range, floor, 0.0f) >= amount)
        return 0.0f;
    for (int i = 0; i < 60; ++i)
    {
        const float mid = 0.5f * (lo + hi);
        if (1.0f - retailKeep(range, floor, mid) < amount)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}

// The median height of the heightfield's finest region (the highest priority), or 0 without one.
float groundMedian()
{
    const heightfield::Region* best = nullptr;
    for (uint32_t i = 0; i < heightfield::regionCount(); ++i)
    {
        const heightfield::Region* r = heightfield::region(i);
        if (r && !r->samples.empty() && (!best || r->desc.priority > best->desc.priority))
            best = r;
    }
    if (!best)
        return 0.0f;
    std::vector<uint16_t> samples = best->samples;
    std::nth_element(samples.begin(), samples.begin() + samples.size() / 2, samples.end());
    return samples[samples.size() / 2] / 65535.0f * best->desc.heightScale + best->desc.heightOffset;
}

struct State
{
    uint64_t generation = ~0ull;  // the heightfield's, when the reference height was taken
    float referenceHeight = 0.0f;
    float inputs[9] = {};         // the range coefficients, the colour and w, and under water
    bool fitted = false;
    fog::Medium medium;
};

State& state()
{
    static State s;
    return s;
}

} // namespace

void fogUpdate(float range)
{
    State& s = state();
    if (!rend::g_raShaderConstants)
    {
        fog::clear();
        return;
    }
    float fogRange[4], fogColour[4];
    std::memcpy(fogRange, rend::raShaderConstantsAt(0xA8), sizeof(fogRange));   // FogRange
    std::memcpy(fogColour, rend::raShaderConstantsAt(0xBC), sizeof(fogColour)); // FogColor, w the floor
    if (!(fogRange[0] > 0.0f) || !std::isfinite(fogRange[0]))
    {
        fog::clear();
        return;
    }
    const bool underWater = rend::cameraIsUnderWater();

    if (heightfield::generation() != s.generation)
    {
        s.generation = heightfield::generation();
        s.referenceHeight = groundMedian();
        s.fitted = false;
    }
    const float inputs[9] = {fogRange[0], fogRange[1], fogRange[2], fogRange[3],
                             fogColour[0], fogColour[1], fogColour[2], fogColour[3], underWater ? 1.0f : 0.0f};
    if (!s.fitted || std::memcmp(inputs, s.inputs, sizeof(inputs)) != 0)
    {
        std::memcpy(s.inputs, inputs, sizeof(inputs));
        s.fitted = true;
        const float half = retailDepth(fogRange, fogColour[3], 0.5f);
        const float tenth = retailDepth(fogRange, fogColour[3], 0.9f);
        fog::Medium m;
        const bool exact = fog::fitDepths(half, tenth, m);
        static const float scaleHeight = envFloat("BF2_REND_VK_FOG_HEIGHT", kScaleHeight);
        m.referenceHeight = s.referenceHeight;
        m.falloff = !underWater && scaleHeight > 0.0f ? 1.0f / scaleHeight : 0.0f;
        for (int i = 0; i < 3; ++i)
            m.colour[i] = toLinear(fogColour[i]);
        m.sunStrength = envFloat("BF2_REND_VK_FOG_SUN", kSunStrength);
        m.sunSharpness = kSunSharpness;
        s.medium = m;

        // Logged on every change but under water, where the blend changes it each frame.
        if (!underWater)
        {
            const float start = -fogRange[2] / fogRange[0], end = fogRange[3] / fogRange[0];
            std::fprintf(stderr,
                         "[rend-vk] fog: retail start %.0f end %.0f base %.2f floor %.2f: 50 %% at %.0f m, 90 %% "
                         "at %.0f m; native start %.0f m, extinction %.5f /m (%s), reference height %.1f m, "
                         "scale height %.0f m; transmittance at those depths %.3f and %.3f, at the range "
                         "(%.0f m) %.3f before the window\n",
                         start, end, -fogRange[1] / fogRange[0], fogColour[3], half, tenth, m.start, m.extinction,
                         exact ? "both depths" : "the 90 % depth alone", m.referenceHeight, scaleHeight,
                         fog::transmittance(m, m.referenceHeight, 0.0f, half),
                         fog::transmittance(m, m.referenceHeight, 0.0f, tenth), range,
                         fog::transmittance(m, m.referenceHeight, 0.0f, range));
            std::fflush(stderr);
        }
    }
    fog::set(s.medium);
}

} // namespace retail
} // namespace rendvk
