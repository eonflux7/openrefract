// rend-rewrite M5.4: the wind; see Wind.h.
#include "Wind.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rendvk {
namespace wind {

namespace {

struct State
{
    bool read = false;
    Settings settings;
    bool haveLast = false;
    gpu::WindState last{};
    bool fixedTime = false;
    double time = 0.0;
    double step = 0.0;  // BF2_REND_VK_WIND_STEP: seconds per frame, 0 for the clock
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

State& state()
{
    static State s;
    return s;
}

void readEnvironment(State& s)
{
    s.read = true;
    if (const char* t = std::getenv("BF2_REND_VK_WIND_TIME"))
    {
        s.fixedTime = true;
        s.time = std::atof(t);
    }
    if (const char* t = std::getenv("BF2_REND_VK_WIND_STEP"))
    {
        s.fixedTime = true;
        s.step = std::max(std::atof(t), 0.0);
        std::fprintf(stderr, "[rend-vk] wind: BF2_REND_VK_WIND_STEP: %g s a frame from %g s\n", s.step, s.time);
        std::fflush(stderr);
    }
    const char* env = std::getenv("BF2_REND_VK_WIND");
    if (!env || !*env)
        return;
    if (std::strcmp(env, "off") == 0 || std::strcmp(env, "0") == 0)
        s.settings.strength = 0.0f;
    else
    {
        float v[6] = {s.settings.strength, s.settings.direction,     s.settings.gustStrength,
                      s.settings.sway,     s.settings.swayFrequency, s.settings.flutterFrequency};
        std::sscanf(env, "%f,%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
        s.settings.strength = v[0];
        s.settings.direction = v[1];
        s.settings.gustStrength = v[2];
        s.settings.sway = v[3];
        s.settings.swayFrequency = v[4];
        s.settings.flutterFrequency = v[5];
    }
    const Settings& w = s.settings;
    std::fprintf(stderr,
                 "[rend-vk] wind: BF2_REND_VK_WIND: strength %g, direction %g degrees, gusts %g, sway %g at %g Hz, "
                 "flutter at %g Hz\n",
                 w.strength, w.direction, w.gustStrength, w.sway, w.swayFrequency, w.flutterFrequency);
    std::fflush(stderr);
}

} // namespace

const Settings& settings()
{
    State& s = state();
    if (!s.read)
        readEnvironment(s);
    return s.settings;
}

void set(const Settings& settings)
{
    State& s = state();
    if (!s.read)
        readEnvironment(s);
    s.settings = settings;
}

gpu::WindState state(const Settings& w, double seconds)
{
    const double radians = double(w.direction) * 3.14159265358979323846 / 180.0;
    gpu::WindState g{};
    const bool on = w.strength != 0.0f;
    g.direction = {on ? float(std::cos(radians)) : 0.0f, on ? float(std::sin(radians)) : 0.0f, w.strength,
                   float(std::fmod(seconds, kWrapSeconds))};
    g.gust = {w.gustStrength, w.gustSize > 0.0f ? w.gustSize : 1.0f, w.gustSpeed, 0.0f};
    g.motion = {w.sway, w.swayFrequency, w.flutterFrequency, 0.0f};
    return g;
}

void frame(gpu::WindState& current, gpu::WindState& previous)
{
    State& s = state();
    const Settings& w = settings();
    double seconds = s.time;
    if (!s.fixedTime)
        seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();
    else
        s.time += s.step;
    current = state(w, seconds);
    previous = s.haveLast ? s.last : current;
    s.last = current;
    s.haveLast = true;
}

} // namespace wind
} // namespace rendvk
