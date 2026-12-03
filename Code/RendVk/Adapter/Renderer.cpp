// rend-rewrite M6.14: the Renderer's device side for the Vulkan renderer (RendDX9/BF2Render.cpp in
// the D3D9 build). The rest of the Renderer is RendDX9/BF2RenderShared.inc, as in the D3D9 build.
//
// What differs from the D3D9 side:
// - No render-path targets: nothing in this build draws into or samples the Renderer's 26 D3D9
//   targets (the hemi scratch texture and the 25 at +0x778..+0x7D4); the native scene keeps its own
//   (Scene/Scene.h). The getters answer null, which every caller in this build takes as the back
//   buffer (XpLightManager's target restore) or does not reach.
// - No frame-latency fences: the graphics layer's two frames in flight bound the latency.
// - The display-mode list and the desktop mode are the screen's (Screen/Screen.h), with the same
//   native policy as the D3D9 build's native arm: every listed size at 32 bits with D24S8 depth and
//   no multisampling, the requested size added when the display does not list it.
// - One window: no extra swap chains (slots +0x34 and +0x40 refuse every chain but the first).
// - No D3D9 back buffer or depth surface (M6.18): the Renderer's references stay null, which the
//   state manager and every reader in this build take as the screen's.
// Design: docs/subsystems/renderer/progress/m6/14-device.md, m6/18-link.md.

#include "../../BF2/RendDX9/BF2RenderShared.inc"

#include "../Screen/Screen.h"

#include <cstdio>
#include <set>
#include <string>

namespace dice {
namespace hfe {
namespace dx9rend {

namespace {

// The render-path targets are not made; the full-size flag still follows the caps, as the D3D9
// side sets it.
void createRendererPathResources(Renderer* renderer)
{
    renderer->m_fullSizeRenderTargets = deviceCapsSupportsFullSizeRenderTargets() ? 1u : 0u;
}

void createFrameFences(Renderer*)
{
}

void frameFenceTick(Renderer*)
{
}

// The screen's modes as policy records.
std::vector<displaymode::Mode> listedScreenModes()
{
    std::vector<displaymode::Mode> modes;
    for (const ::rendvk::screen::Mode& m : ::rendvk::screen::modes())
    {
        if (m.width > 65535 || m.height > 65535 || m.refresh > 65535)
            continue;
        const displaymode::Mode mode = {m.width, m.height, m.refresh};
        modes.push_back(mode);
    }
    return modes;
}

Mode40 modeRecord(unsigned int width, unsigned int height, unsigned int refresh)
{
    Mode40 rec;
    rec.width = static_cast<unsigned short>(width);
    rec.height = static_cast<unsigned short>(height);
    rec.refresh = static_cast<unsigned short>(refresh);
    rec.bpp = 32;
    rec.depthFormats.push_back(D3DFMT_D24S8);
    rec.multiSample.push_back({D3DMULTISAMPLE_NONE, 0});
    return rec;
}

// Builds the mode list once: the screen's modes, then the requested size at 60 Hz and the desktop
// rate when the display does not list it (as the D3D9 build's native arm does: any window size can
// be presented, and the options page must find the request).
void buildModeListImpl(RendDX9Base* b)
{
    if (!b->modeList.empty())
        return;
    for (const displaymode::Mode& m : listedScreenModes())
        b->modeList.push_back(modeRecord(m.width, m.height, m.refresh));

    const unsigned int w = b->modeWidth, h = b->modeHeight;
    if (w < 1 || h < 1 || w > 8192 || h > 8192)
        return;
    for (const Mode40& m : b->modeList)
        if (m.width == w && m.height == h)
            return;
    std::vector<unsigned short> rates(1, 60);
    const ::rendvk::screen::Mode desktop = ::rendvk::screen::desktopMode();
    if (desktop.refresh > 0 && desktop.refresh != 60 && desktop.refresh <= 65535)
        rates.push_back(static_cast<unsigned short>(desktop.refresh));
    for (unsigned short hz : rates)
    {
        b->modeList.push_back(modeRecord(w, h, hz));
        ::renddx9abi::logf("buildModeList: requested %ux%u not listed by the display; added @%uHz", w, h,
                           static_cast<unsigned int>(hz));
    }
}

} // anonymous namespace

// A fullscreen start without GSWindowSizeX/Y at a size the display does not list starts at the
// policy's preferred mode instead, and the host's client takes the same size (the D3D9 build's
// native arm, on the screen's modes).
void fitFullscreenStartMode(void* renderer)
{
    RendDX9Base* const b = reinterpret_cast<RendDX9Base*>(renderer);
    if (!b->fullscreen)
        return;
    if (readIntSetting("GSWindowSizeX", 0) != 0 && readIntSetting("GSWindowSizeY", 0) != 0)
        return;
    const std::vector<displaymode::Mode> modes = listedScreenModes();
    if (modes.empty() || displaymode::listsSize(&modes[0], modes.size(), b->modeWidth, b->modeHeight))
        return;
    const ::rendvk::screen::Mode d = ::rendvk::screen::desktopMode();
    const displaymode::Mode desk = {d.width, d.height, d.refresh};
    const int index = displaymode::preferredMode(&modes[0], modes.size(), desk, 800);
    if (index < 0)
        return;
    const displaymode::Mode& chosen = modes[index];
    ::renddx9abi::logf("fitFullscreenStartMode: requested %ux%u not listed by the display; starting at "
                       "%ux%u@%uHz (desktop %ux%u)",
                       b->modeWidth, b->modeHeight, chosen.width, chosen.height, chosen.refresh, desk.width,
                       desk.height);
    b->modeWidth = static_cast<unsigned short>(chosen.width);
    b->modeHeight = static_cast<unsigned short>(chosen.height);
    b->modeRefresh = static_cast<unsigned short>(chosen.refresh);
    host::ClientHost::instance().resizeClient(static_cast<int>(chosen.width), static_cast<int>(chosen.height));
}

// Slot +0x34 draws an object into the second window's swap chain (the editor's). One window only:
// logged once and refused, drawing nothing.
bool Renderer::slot_0x34(void*, const RenderFlags*)
{
    static bool logged = false;
    if (!logged)
        ::renddx9abi::logf("Renderer::slot_0x34: no second window in the Vulkan renderer; nothing drawn");
    logged = true;
    return true;
}

// Slot +0x40: render target 0 becomes the back buffer of chain `index`. Only chain 0, the screen,
// exists, and the 2D halves draw to it whenever no other target is set: render target 0 is reset to
// it (null).
bool Renderer::slot_0x40(unsigned int index)
{
    RendDX9Base* const base = reinterpret_cast<RendDX9Base*>(this);
    if (index != 0)
    {
        ::renddx9abi::logf("RendDX9Draw.cpp:219 Failed to get swap chain back buffer. Chain no: %d",
                           static_cast<int>(index));
        return false;
    }
    stateManagerSetRenderTarget(0, 0);
    base->currentSwapChain = index;
    return true;
}

// A retail path that draws or captures through D3D9: reported once per path, and nothing is done.
void d3d9PathRefused(const char* path)
{
    static std::set<std::string> logged;
    if (!logged.insert(path).second)
        return;
    std::fprintf(stderr, "[rend-vk] %s works through D3D9, which the Vulkan build does not have; refused "
                         "(logged once)\n", path);
    std::fflush(stderr);
}

// The screen's desktop mode.
bool Renderer::getDesktopMode(unsigned int& width, unsigned int& height, unsigned int& refreshHz)
{
    const ::rendvk::screen::Mode mode = ::rendvk::screen::desktopMode();
    if (!mode.width || !mode.height)
        return false;
    width = mode.width;
    height = mode.height;
    refreshHz = mode.refresh;
    return true;
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice
