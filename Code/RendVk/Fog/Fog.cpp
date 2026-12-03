// rend-rewrite M6.8: the fog's CPU side (Fog/Fog.h). Design: docs/subsystems/renderer/ (M6.8).
#include "Fog.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace rendvk {
namespace fog {

namespace {

struct State
{
    bool set = false;
    Medium medium;
};

State& state()
{
    static State s;
    return s;
}

bool disabled()
{
    static const bool off = [] {
        const char* v = std::getenv("BF2_REND_VK_FOG");
        return v && std::strcmp(v, "off") == 0;
    }();
    return off;
}

float luminance(const float c[3])
{
    return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
}

} // namespace

bool fitDepths(float half, float tenth, Medium& m)
{
    const float ln2 = std::log(2.0f), ln10 = std::log(10.0f);
    // exp(-e (d - s)) is 1/2 at `half` and 1/10 at `tenth`: (tenth - s) / (half - s) = ln10 / ln2.
    const float ratio = ln10 / ln2;
    float start = (ratio * half - tenth) / (ratio - 1.0f);
    bool exact = true;
    if (start < 0.0f || !(tenth > half))
    {
        start = 0.0f;
        exact = false;
    }
    m.start = start;
    m.extinction = exact ? ln2 / std::max(half - start, 1e-3f) : ln10 / std::max(tenth, 1e-3f);
    return exact;
}

float transmittance(const Medium& m, float eyeY, float dirY, float distance)
{
    const double start = std::min(m.start, distance);
    const double length = distance - start;
    if (m.extinction <= 0.0f || length <= 0.0)
        return 1.0f;
    const double k = m.falloff;
    const double startY = eyeY + dirY * start;
    const double density = m.extinction * std::exp(std::max(-80.0, std::min(80.0, -k * (startY - m.referenceHeight))));
    const double b = std::max(-80.0, std::min(80.0, k * dirY * length));
    const double mean = std::fabs(b) > 1e-4 ? (1.0 - std::exp(-b)) / b : 1.0 - 0.5 * b;
    return static_cast<float>(std::exp(-density * length * mean));
}

void set(const Medium& m)
{
    State& s = state();
    s.set = true;
    s.medium = m;
}

void clear()
{
    state().set = false;
}

gpu::FogFrame frame(float range, const float sunDirection[3], const float sunIlluminance[3])
{
    gpu::FogFrame f{};
    const State& s = state();
    if (!s.set || disabled())
        return f;
    const Medium& m = s.medium;
    f.medium = {m.extinction, m.start, m.referenceHeight, m.falloff};
    f.colour = {m.colour[0], m.colour[1], m.colour[2], std::max(range, 0.0f)};
    // The sun's lobe: the sun's chromaticity at the fog colour's luminance times the strength.
    const float sunLuminance = luminance(sunIlluminance);
    const bool sun = sunLuminance > 0.0f &&
                     (sunDirection[0] != 0.0f || sunDirection[1] != 0.0f || sunDirection[2] != 0.0f);
    if (sun)
    {
        const float scale = luminance(m.colour) * m.sunStrength / sunLuminance;
        f.sun = {sunIlluminance[0] * scale, sunIlluminance[1] * scale, sunIlluminance[2] * scale, m.sunSharpness};
        const float length = std::sqrt(sunDirection[0] * sunDirection[0] + sunDirection[1] * sunDirection[1] +
                                       sunDirection[2] * sunDirection[2]);
        // Towards the sun: against the direction its light travels.
        f.sunDirection = {-sunDirection[0] / length, -sunDirection[1] / length, -sunDirection[2] / length, 0.0f};
    }
    else
        f.sun = {0.0f, 0.0f, 0.0f, 1.0f};
    f.window = {kWindowStart, kHorizonBand, 0.0f, 0.0f};
    return f;
}

} // namespace fog
} // namespace rendvk
