// rend-rewrite M5.11: the retail import of water; see Water.h.
#include "Water.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace rendvk {
namespace retail {

namespace {

// The extinction of the clearest channel, per metre: the bed fades to a third behind about nine
// metres of water (the way down and up). One value for every level; chosen by eye.
constexpr float kClarity = 0.12f;
// The darkest channel's extinction at most this many times the clearest's.
constexpr float kMaxExtinctionRatio = 6.0f;
// The scattering's share of the extinction per unit of the light deep water sends back: deep water
// lit by the sun and the sky returns about a fifth of its single-scattering albedo, as a white
// diffuser's share (Water/Water.h's in-scattering).
constexpr float kAlbedoPerReflectance = 5.0f;
constexpr float kMaxAlbedo = 0.9f;

struct State
{
    bool converted = false;
    TerrainWater last;
    water::Desc base;
    uint32_t generation = 0;
    material::Instance sea;
};

State& state()
{
    static State s;
    return s;
}

float linear(float display)
{
    return std::pow(std::max(display, 0.0f), 2.2f);
}

bool same(const TerrainWater& a, const TerrainWater& b)
{
    return std::memcmp(a.colour, b.colour, sizeof(a.colour)) == 0 &&
           std::memcmp(a.scroll, b.scroll, sizeof(a.scroll)) == 0 && a.animationSpeed == b.animationSpeed;
}

void convert(const TerrainWater& w)
{
    State& s = state();
    // The wind: the scroll's direction (u along world x, v along z), its speed from the scroll's
    // length and the animation speed (Water.con's 0.1 to 0.85 and 50 to 150 give 4 to 9 m/s).
    const float length = std::sqrt(w.scroll[0] * w.scroll[0] + w.scroll[1] * w.scroll[1]);
    water::Settings ws = water::settings();
    ws.windDirection = length > 0.0f ? std::atan2(w.scroll[1], w.scroll[0]) * 57.29578f : 45.0f;
    ws.windSpeed = std::min(std::max(2.5f + 6.0f * std::min(length, 1.0f) + w.animationSpeed / 50.0f, 3.0f), 12.0f);
    water::set(ws);

    // The light: deep water's colour as each channel's reflectance.
    float reflectance[3];
    float brightest = 1e-4f;
    for (int c = 0; c < 3; ++c)
    {
        reflectance[c] = linear(w.colour[c]);
        brightest = std::max(brightest, reflectance[c]);
    }
    water::Desc d;
    for (int c = 0; c < 3; ++c)
    {
        const float r = std::max(reflectance[c], brightest / (kMaxExtinctionRatio * kMaxExtinctionRatio));
        const float extinction = kClarity * std::sqrt(brightest / r);
        const float albedo = std::min(std::max(kAlbedoPerReflectance * reflectance[c], 0.001f), kMaxAlbedo);
        d.scattering[c] = albedo * extinction;
        d.absorption[c] = (1.0f - albedo) * extinction;
    }
    s.base = d;
    s.last = w;
    s.converted = true;
    ++s.generation;
    std::fprintf(stderr,
                 "[rend-vk] water import: colour %.3f %.3f %.3f, scroll %.2f %.2f, speed %.0f -> wind %.1f m/s towards "
                 "%.0f degrees, absorption %.4f %.4f %.4f, scattering %.4f %.4f %.4f per metre\n",
                 w.colour[0], w.colour[1], w.colour[2], w.scroll[0], w.scroll[1], w.animationSpeed, ws.windSpeed,
                 ws.windDirection, d.absorption[0], d.absorption[1], d.absorption[2], d.scattering[0], d.scattering[1],
                 d.scattering[2]);
    std::fflush(stderr);
}

} // namespace

void terrainWater(const TerrainWater& settings, bool sea, float seaLevel)
{
    State& s = state();
    if (!s.converted || !same(settings, s.last))
    {
        convert(settings);
        const water::Desc d = waterSurface(0.0f, "sea");
        if (s.sea)
            water::update(s.sea, d);
        else
            s.sea = water::create(d);
    }
    water::setSea(sea, seaLevel, s.sea);
}

water::Desc waterSurface(float size, const char* name)
{
    water::Desc d = state().base;
    water::weightsForSize(size, d.waves);
    d.name = name;
    return d;
}

uint32_t waterGeneration()
{
    return state().generation;
}

void waterRelease()
{
    State& s = state();
    water::setSea(false, 0.0f, material::Instance());
    material::destroy(s.sea);
    s.sea = material::Instance();
    s.converted = false;
}

} // namespace retail
} // namespace rendvk
