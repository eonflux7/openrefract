// rend-rewrite M6.12: the game's video options drive the native systems; see VideoOptions.h. Built
// into the renderer image, where the video options live. Retail layer (README, Rules). Design:
// docs/subsystems/renderer/ (M6.12).
//
// The options, by index (IVideoOptions::getQuality), and what each sets:
// - 4 dynamic shadows, 0 to 3: the sun's cascades off, low, medium or high (shadow::Quality);
// - 3 lighting, 0 to 3: the lights low (none listed), medium, high, high (owner decision: ultra is
//   outside the measured frame budget and stays a test setting);
// - 1 geometry, 1 to 3: the pixel cull's minimum radius on screen, 6, 4 or 2 pixels
//   (gpuscene::setMinPixels), besides what the engine already does with it;
// - 7 texture filtering, 1 to 3: the samplers' anisotropy capped at 1 or 4, or each its own (4 to 16)
//   (gfx::Device::setAnisotropyCap);
// - the anti-aliasing entry, "Off", "Low", "Medium" or "High" (the list VideoOptions.cpp offers in
//   this build): off, SMAA, SMAA T2x or temporal.
// The terrain, effects and texture options act through the engine's own systems (M6.1's table); the
// shader path has no counterpart. A value is handed over only when it changes, so the console rows
// (renderer.antiAliasing) keep what they set until the menu changes that option again.
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/Game/Main/IVideoOptions.h"

#include "VideoOptions.h"

#include "../Screen/Screen.h"
#include "../GpuScene/GpuScene.h"
#include "../Lights/Lights.h"
#include "../Scene/AntiAliasing.h"
#include "../Shadow/Shadow.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace rendvk {
namespace retail {

namespace {

struct Pinned
{
    bool shadows = std::getenv("BF2_REND_VK_SHADOWS") != nullptr;
    bool lights = std::getenv("BF2_REND_VK_LIGHTS") != nullptr;
    bool pixels = std::getenv("BF2_REND_VK_CULL_PIXELS") != nullptr;
    bool antiAliasing = std::getenv("BF2_REND_VK_ANTI_ALIASING") != nullptr;
    int anisotropy = [] {
        const char* v = std::getenv("BF2_REND_VK_ANISOTROPY");
        return v ? std::atoi(v) : -1;
    }();
};

struct Applied
{
    int shadows = -1;
    int lighting = -1;
    int geometry = -1;
    int filtering = -1;
    std::string antiAliasing;
    bool first = true;
};

const Pinned& pinned()
{
    static const Pinned p;
    return p;
}

void report(const char* option, const char* value, bool pin)
{
    std::fprintf(stderr, "[rend-vk] video options: %s %s%s\n", option, value,
                 pin ? " (pinned by its environment variable; the option is ignored)" : "");
}

shadow::Quality shadowQuality(int q)
{
    switch (q)
    {
    case 1: return shadow::Quality::low;
    case 2: return shadow::Quality::medium;
    case 3: return shadow::Quality::high;
    default: return shadow::Quality::off;
    }
}

lights::Quality lightQuality(int q)
{
    switch (q)
    {
    case 1: return lights::Quality::medium;
    case 2:
    case 3: return lights::Quality::high;
    default: return lights::Quality::low;
    }
}

float cullPixels(int q)
{
    switch (q)
    {
    case 1: return 6.0f;
    case 2: return 4.0f;
    default: return 2.0f;
    }
}

uint8_t anisotropyCap(int q)
{
    switch (q)
    {
    case 1: return 1;
    case 2: return 4;
    default: return 0;  // each sampler its own
    }
}

bool antiAliasingMode(const std::string& name, aa::Mode& mode)
{
    if (name == "Off") mode = aa::Mode::off;
    else if (name == "Low") mode = aa::Mode::smaa;
    else if (name == "Medium") mode = aa::Mode::smaaT2x;
    else if (name == "High") mode = aa::Mode::temporal;
    else return false;
    return true;
}

} // namespace

void videoOptionsUpdate()
{
    ::dice::hfe::IVideoOptions* const options = ::dice::hfe::dx9rend::rendererGetVideoOptions();
    if (!options)
        return;
    static Applied applied;
    const Pinned& pin = pinned();
    char text[32];

    const int shadows = options->getQuality(4);
    if (shadows != applied.shadows)
    {
        applied.shadows = shadows;
        if (!pin.shadows)
            shadow::setQuality(shadowQuality(shadows));
        std::snprintf(text, sizeof(text), "%d", shadows);
        report("dynamic shadows", text, pin.shadows);
    }

    const int lighting = options->getQuality(3);
    if (lighting != applied.lighting)
    {
        applied.lighting = lighting;
        if (!pin.lights)
            lights::setQuality(lightQuality(lighting));
        std::snprintf(text, sizeof(text), "%d", lighting);
        report("lighting", text, pin.lights);
    }

    const int geometry = options->getQuality(1);
    if (geometry != applied.geometry)
    {
        applied.geometry = geometry;
        if (!pin.pixels)
            gpuscene::setMinPixels(cullPixels(geometry));
        std::snprintf(text, sizeof(text), "%d (%.0f pixels)", geometry, gpuscene::minPixels());
        report("geometry", text, pin.pixels);
    }

    gfx::Device* const device = rendvk::device();
    const int filtering = options->getQuality(7);
    if (device && (filtering != applied.filtering || applied.first))
    {
        applied.filtering = filtering;
        const bool pinnedCap = pin.anisotropy >= 0;
        device->setAnisotropyCap(pinnedCap ? static_cast<uint8_t>(pin.anisotropy > 16 ? 16 : pin.anisotropy)
                                           : anisotropyCap(filtering));
        std::snprintf(text, sizeof(text), "%d", filtering);
        report("texture filtering", text, pinnedCap);
        applied.first = false;
    }

    const std::string& antiAliasing = options->getDynamicOption(0);
    if (antiAliasing != applied.antiAliasing)
    {
        applied.antiAliasing = antiAliasing;
        aa::Mode mode;
        const bool known = antiAliasingMode(antiAliasing, mode);
        if (known && !pin.antiAliasing)
            aa::setMode(mode);
        report("anti-aliasing", antiAliasing.empty() ? "(none selected)" : antiAliasing.c_str(),
               pin.antiAliasing);
    }
}

} // namespace retail
} // namespace rendvk
