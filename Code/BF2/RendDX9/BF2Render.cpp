// Path: attested by RendDX9.dll __FILE__ at 0x101E00A0 (initialize, line 437).
// The Renderer's device side: the render-path targets, the frame-latency fences, the display-mode
// list and fullscreen start mode, the extra swap chains (slots +0x34 and +0x40) and the desktop mode.
// The rest of the Renderer is BF2RenderShared.inc, which the Vulkan renderer's adapter shares
// (rend-rewrite M6.14, RendVk/Adapter/Renderer.cpp).

#include "BF2RenderShared.inc"

#ifdef BF2_IMAGE_RENDDX9

namespace dice {
namespace hfe {
namespace dx9rend {

namespace {

// A viewport extent scaled by the reciprocal of the hemi scale, truncated to an integer. The retail body
// keeps 1.0f / scale in an x87 register and multiplies the extent by it before the truncating store.
inline int scaledViewportExtent(float extent, float scale)
{
#if !defined(_MSC_VER)
    // [CHOSEN, not recovered] Preserve the unspilled extended-precision reciprocal.
    const bf2x87::Real inverse = bf2x87::div(bf2x87::wide(1.0f), bf2x87::wide(scale));
    return bf2x87::toIntTruncate(bf2x87::mul(inverse, bf2x87::wide(extent)));
#else
    return static_cast<int>(extent * (1.0f / scale));
#endif
}

// PE 0x100278B0 (listing read). These are Renderer-owned path targets, created after LightManager's own
// shadow resources. No failure checks were present in retail; null wrappers remain null and are handled
// by the same downstream target-selection fallbacks. The hemi scratch texture is the viewport divided by
// the hemi scale; the full-size arm then reads the viewport a second time and truncates it to integers
// (quarter sizes are signed divisions by four); the other arm uses fixed 512x512, 512x128 and 128x128.
void createRendererPathResources(Renderer* renderer)
{
    const int oldManaged = dx9rend::textureManagerSwapManaged(0);
    dx9rend::IRenderView* const view = static_cast<dx9rend::IRenderView*>(
        reinterpret_cast<RendDX9Base*>(renderer)->renderView);
    float* const viewport = view->getViewport();
    const float scale = renderer->m_f58C;                                  // +0x58C
    const int scaledWidth = scaledViewportExtent(viewport[2], scale);
    const int scaledHeight = scaledViewportExtent(viewport[3], scale);
    renderer->setHemiScratchTexture(
        static_cast<dx9rend::EngineTexture*>(dx9rend::textureManagerCreateEmpty(
            static_cast<unsigned int>(scaledWidth), static_cast<unsigned int>(scaledHeight),
            D3DFMT_A8R8G8B8, 1, D3DUSAGE_RENDERTARGET, 0)));

    const bool fullSize = dx9rend::deviceCapsSupportsFullSizeRenderTargets();
    renderer->m_fullSizeRenderTargets = fullSize ? 1u : 0u;              // +0x6BC
    int width = 512;
    int height = 512;
    int halfHeight = 128;
    int quarterWidth = 128;
    int quarterHeight = 128;
    if (fullSize)
    {
        float* const fullViewport = view->getViewport();                   // second read, as shipped
        width = static_cast<int>(fullViewport[2]);
        height = static_cast<int>(fullViewport[3]);
        halfHeight = height / 4;
        quarterWidth = width / 4;
        quarterHeight = height / 4;
    }

    pathTarget(renderer, 0x788) =
        static_cast<dx9rend::EngineTexture*>(dx9rend::textureManagerCreateEmpty(
            static_cast<unsigned int>(width), static_cast<unsigned int>(height),
            D3DFMT_A8R8G8B8, 1, D3DUSAGE_RENDERTARGET, 0));
    pathTarget(renderer, 0x7A0) =
        static_cast<dx9rend::EngineTexture*>(dx9rend::textureManagerCreateEmpty(
            static_cast<unsigned int>(width), static_cast<unsigned int>(halfHeight),
            D3DFMT_A8R8G8B8, 1, D3DUSAGE_RENDERTARGET, 0));
    for (unsigned int offset = 0x7A4; offset <= 0x7C8; offset += 4)
    {
        pathTarget(renderer, offset) =
            static_cast<dx9rend::EngineTexture*>(dx9rend::textureManagerCreateEmpty(
                static_cast<unsigned int>(quarterWidth), static_cast<unsigned int>(quarterHeight),
                D3DFMT_A8R8G8B8, 1, D3DUSAGE_RENDERTARGET, 0));
    }
    dx9rend::textureManagerSwapManaged(oldManaged);
}

// Step 13 of Renderer::initialize: the five event queries used as the frame-latency fence ring.
void createFrameFences(Renderer* renderer)
{
#if defined(_M_IX86)
    void** slot = reinterpret_cast<void**>(reinterpret_cast<char*>(renderer) + 0x5A4);
#else
    // [CHOSEN, not recovered] c-loopback: the retail offset is m_frameFences only on x86 (the
    // static_asserts above). On LP64 +0x5A4 lies inside the base's embedded VideoOptions and
    // the five pointers overwrote aaDescriptors' capacity word: the first profile login then
    // crashed in buildAAList's push_back.
    void** slot = renderer->m_frameFences;
#endif
    for (int i = 0; i < 5; ++i)
        slot[i] = queryManagerCreateQuery(D3DQUERYTYPE_EVENT);

    ::renddx9abi::logf("Renderer::initialize: step 13 done - five D3DQUERYTYPE_EVENT fences at "
                       "+0x5A4: %08X %08X %08X %08X %08X",
                       ::renddx9abi::addr(slot[0]), ::renddx9abi::addr(slot[1]),
                       ::renddx9abi::addr(slot[2]), ::renddx9abi::addr(slot[3]),
                       ::renddx9abi::addr(slot[4]));
}

// The end of Renderer::renderFrame: the GPU-throttle fence ring issues this frame's fence and blocks
// on the one from ring-size frames ago.
void frameFenceTick(Renderer* renderer)
{
    const unsigned int count = renderer->m_renderAheadLimit;
    if (count)
    {
        queryIssueEnd(renderer->m_frameFences[renderer->m_fenceCursor % count]);
        const unsigned int cursor = ++renderer->m_fenceCursor;
        queryWaitDone(renderer->m_frameFences[(cursor - count) % count]);
    }
}

} // anonymous namespace

// The display-mode enumeration (Renderer slot +0x3C, 0x10007420, and its helpers). Builds the
// Renderer's Mode40 list from the D3D adapter modes, cross-checked against the Win32 display list and
// annotated with each mode's supported depth-stencil formats. VideoOptions::buildResolutionList
// (sub_10010710) reads this list to fill the menu's resolution strings.

int bitsPerPixel(unsigned int d3dFormat);   // RendDX9Types.cpp - D3DFORMAT -> bpp

namespace {

#if defined(_WIN32)
// PE 0x1000CEE0: narrows an adapter display mode into the 40-byte mode record (width, height and
// refresh as words, the bit depth through bitsPerPixel of the format); the member vectors
// default-construct.
Mode40 modeFromAdapterMode(const D3DDISPLAYMODE& mode)
{
    Mode40 rec;
    rec.width   = static_cast<unsigned short>(mode.Width);
    rec.height  = static_cast<unsigned short>(mode.Height);
    rec.refresh = static_cast<unsigned short>(mode.RefreshRate);
    rec.bpp     = static_cast<unsigned char>(bitsPerPixel(mode.Format));
    return rec;
}
#endif

#if defined(__APPLE__) || defined(BF2_LINUX_CLIENT)
// [CHOSEN, not recovered] Native screen metadata (Linux: issue #36). The host never
// switches display modes; records describe render sizes, not exclusive modes.
// [RETIRE-WHEN: macos-display-mode-policy] Validate this G3 policy on Intel and M2;
// settle the plan's fractional-resolution/Retina policy before retiring the debt.
void injectRequestedMode(RendDX9Base* b);

// The adapter's X8R8G8B8 modes as policy records (the sizes buildModeListImpl lists).
std::vector<displaymode::Mode> listedAdapterModes(RendDX9Base* b)
{
    std::vector<displaymode::Mode> modes;
    const UINT count = b->d3d9->GetAdapterModeCount(b->adapter, D3DFMT_X8R8G8B8);
    for (UINT i = 0; i < count; ++i)
    {
        D3DDISPLAYMODE mode = {};
        if (FAILED(b->d3d9->EnumAdapterModes(b->adapter, D3DFMT_X8R8G8B8, i, &mode)) ||
            mode.Width > 65535 || mode.Height > 65535 || mode.RefreshRate > 65535)
            continue;
        const displaymode::Mode m = { mode.Width, mode.Height, mode.RefreshRate };
        modes.push_back(m);
    }
    return modes;
}

void buildModeListImpl(RendDX9Base* b)
{
    if (!b->modeList.empty() || !b->d3d9) return;
    const UINT count = b->d3d9->GetAdapterModeCount(b->adapter, D3DFMT_X8R8G8B8);
    for (UINT i = 0; i < count; ++i)
    {
        D3DDISPLAYMODE mode = {};
        if (FAILED(b->d3d9->EnumAdapterModes(b->adapter, D3DFMT_X8R8G8B8, i, &mode)) ||
            mode.Width > 65535 || mode.Height > 65535 || mode.RefreshRate > 65535)
            continue;
        Mode40 rec;
        rec.width = static_cast<unsigned short>(mode.Width);
        rec.height = static_cast<unsigned short>(mode.Height);
        rec.refresh = static_cast<unsigned short>(mode.RefreshRate);
        rec.bpp = 32;
        if (SUCCEEDED(b->d3d9->CheckDeviceFormat(b->adapter, static_cast<D3DDEVTYPE>(b->deviceType),
            mode.Format, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D24S8)))
            rec.depthFormats.push_back(D3DFMT_D24S8);
        rec.multiSample.push_back({D3DMULTISAMPLE_NONE, 0});
        b->modeList.push_back(rec);
    }
    injectRequestedMode(b);
}

// [CHOSEN, not recovered] [RETIRE-WHEN: macos-display-mode-policy] A size the display does not
// list joins the list when it was requested for a window, or explicitly (+szx/+szy, i.e.
// GSWindowSizeX/Y) for fullscreen: any client size can be presented, and setDynamicOption must
// find the request (the M2's built-in panel has no 800x600). A fullscreen start without +szx/+szy
// does not reach here with an unlisted size: fitFullscreenStartMode already replaced the engine
// default. This backend never switches display modes and presents at the panel's rate, so the size
// is added at the desktop rate and at the 60 Hz the game's defaults name.
void injectRequestedMode(RendDX9Base* b)
{
    const unsigned int w = b->modeWidth, h = b->modeHeight;
    if (w < 1 || h < 1 || w > 8192 || h > 8192)
        return;
    for (const Mode40& m : b->modeList)
        if (m.width == w && m.height == h)
            return;
    D3DDISPLAYMODE desktop = {};
    std::vector<unsigned short> rates(1, 60);
    if (SUCCEEDED(b->d3d9->GetAdapterDisplayMode(b->adapter, &desktop)) &&
        desktop.RefreshRate > 0 && desktop.RefreshRate != 60 && desktop.RefreshRate <= 65535)
        rates.push_back(static_cast<unsigned short>(desktop.RefreshRate));
    for (unsigned short hz : rates)
    {
        Mode40 rec;
        rec.width = static_cast<unsigned short>(w);
        rec.height = static_cast<unsigned short>(h);
        rec.refresh = hz;
        rec.bpp = 32;
        if (SUCCEEDED(b->d3d9->CheckDeviceFormat(b->adapter, static_cast<D3DDEVTYPE>(b->deviceType),
            D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D24S8)))
            rec.depthFormats.push_back(D3DFMT_D24S8);
        rec.multiSample.push_back({D3DMULTISAMPLE_NONE, 0});
        b->modeList.push_back(rec);
        ::renddx9abi::logf("buildModeList: requested %ux%u not listed by the display; added @%uHz",
                           w, h, static_cast<unsigned int>(hz));
    }
}
#else
// PE 0x1000CD20. Every depth other than 32 selects R5G6B5.
D3DFORMAT formatFromBpp(unsigned int bpp)
{
    return static_cast<D3DFORMAT>(2u * (bpp != 32u) + 21u);
}

// sub_10006990 - enumerate the adapter's modes for R5G6B5 (16-bit) then X8R8G8B8 (32-bit), keeping
// (when minRes) only >= 640x480 @ 60Hz. Appends each D3DDISPLAYMODE to `out`.
void enumAdapterModes(RendDX9Base* b, bool minRes, std::vector<D3DDISPLAYMODE>& out)
{
    const D3DFORMAT passes[2] = { D3DFMT_R5G6B5, D3DFMT_X8R8G8B8 };
    for (int p = 0; p < 2; ++p)
    {
        const UINT count = b->d3d9->GetAdapterModeCount(b->adapter, passes[p]);
        for (UINT i = 0; i < count; ++i)
        {
            D3DDISPLAYMODE m;
            if (FAILED(b->d3d9->EnumAdapterModes(b->adapter, passes[p], i, &m)))
                continue;
            if (!minRes || (m.Width >= 640 && m.Height >= 480 && m.RefreshRate >= 60))
                out.push_back(m);
        }
    }
}

// sub_10006B40 - the Win32 display list, used only to cross-check the D3D modes. Keeps 16/32bpp modes
// with no special flags, matching the min-resolution and (optional) 4:3 gates.
void enumDevModes(bool aspect43, bool minRes, std::vector<DEVMODEA>& out)
{
    for (DWORD i = 0; ; ++i)
    {
        DEVMODEA dm;
        ::memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(DEVMODEA);
        if (!EnumDisplaySettingsA(0, i, &dm))
            break;
        if (dm.dmDisplayFlags != 0)
            continue;
        if (dm.dmBitsPerPel != 16 && dm.dmBitsPerPel != 32)
            continue;
        if (minRes && !(dm.dmPelsWidth >= 640 && dm.dmPelsHeight >= 480 && dm.dmDisplayFrequency >= 60))
            continue;
        if (aspect43)
        {
            const double r = (double)dm.dmPelsWidth / (double)dm.dmPelsHeight - 1.3333334;
            if (r > 0.1 || r < -0.1)
                continue;
        }
        out.push_back(dm);
    }
}

// sub_10006C60 - fill each mode's depth-stencil format list by probing D3DFMT_D32 (71) and
// D3DFMT_D24S8 (75) with CheckDeviceFormat; the mode's own bpp gives the adapter format.
void fillDepthFormats(RendDX9Base* b)
{
    const D3DFORMAT probes[2] = { D3DFMT_D32, D3DFMT_D24S8 };
    for (std::vector<Mode40>::iterator rec = b->modeList.begin(); rec != b->modeList.end(); ++rec)
    {
        const D3DFORMAT adapterFmt = formatFromBpp(rec->bpp);
        for (int k = 0; k < 2; ++k)
        {
            if (SUCCEEDED(b->d3d9->CheckDeviceFormat(b->adapter, static_cast<D3DDEVTYPE>(b->deviceType),
                                                     adapterFmt, D3DUSAGE_DEPTHSTENCIL,
                                                     D3DRTYPE_SURFACE, probes[k])))
                rec->depthFormats.push_back(static_cast<unsigned int>(probes[k]));
        }
    }
}

// sub_10007420's body, non-virtual so it can be reached both through the Renderer vtable (slot +0x3C)
// and directly (rendererGetModeList): VideoOptions::initialize builds the list during construction,
// when the object's vptr is not yet guaranteed to be the Renderer vtable. Rebuilds once: enumerate the
// adapter modes (>=640x480@60), cross-check each against the Win32 display list (kept only when that
// list is non-empty), push the survivors as Mode40 headers, then annotate each with its supported
// depth-stencil formats.
void buildModeListImpl(RendDX9Base* b)
{
    if (!b->modeList.empty())
        return;      // already built
    if (!b->d3d9)
        return;

    std::vector<DEVMODEA>       devModes;
    std::vector<D3DDISPLAYMODE> adapterModes;

    enumDevModes(false /*aspect43*/, true /*minRes*/, devModes);
    enumAdapterModes(b, true /*minRes*/, adapterModes);
    const bool haveDevModes = !devModes.empty();

    for (std::vector<D3DDISPLAYMODE>::const_iterator m = adapterModes.begin();
         m != adapterModes.end(); ++m)
    {
        Mode40 rec = modeFromAdapterMode(*m);

        bool keep = !haveDevModes;   // no Win32 list -> keep every enumerated mode (the shipped v29 gate)
        if (haveDevModes)
        {
            for (std::vector<DEVMODEA>::const_iterator dm = devModes.begin(); dm != devModes.end();
                 ++dm)
            {
                if (dm->dmPelsWidth == m->Width && dm->dmPelsHeight == m->Height &&
                    dm->dmDisplayFrequency == m->RefreshRate &&
                    dm->dmBitsPerPel == rec.bpp)
                {
                    keep = true;
                    break;
                }
            }
        }
        if (keep)
            b->modeList.push_back(rec);
    }

    fillDepthFormats(b);
}
#endif

} // anonymous namespace

#if defined(__APPLE__)
// [CHOSEN, not recovered] Native full screen presents an internal render size; it must not
// restore BF2Render's stale startup carrier over a mode already applied by VideoOptions.
void prepareMacFullscreenMode(void* renderer, renddx9abi::HostDisplayMode& mode)
{
    const RendDX9Base* const b = static_cast<RendDX9Base*>(renderer);
    mode.width = b->modeWidth;
    mode.height = b->modeHeight;
    mode.refreshHz = b->modeRefresh;
    mode.bpp = b->modeBpp;
    mode.depthFormats = b->depthFormats;
    mode.multiSamples = b->multiSamples;
    mode.vsync = b->vsync;
    mode.windows = b->windows;

    if (!mode.fullscreen)
        return;

    // Use adapter enumeration, not modeList: injectRequestedMode can add window-only sizes.
    const std::vector<displaymode::Mode> modes = listedAdapterModes(static_cast<RendDX9Base*>(renderer));
    bool listed = false;
    for (const auto& m : modes)
        if (m.width == mode.width && m.height == mode.height && m.refresh == mode.refreshHz)
            listed = true;
    if (!listed)
    {
        D3DDISPLAYMODE desktop = {};
        int index = -1;
        if (SUCCEEDED(b->d3d9->GetAdapterDisplayMode(b->adapter, &desktop)))
        {
            const displaymode::Mode desk = {desktop.Width, desktop.Height, desktop.RefreshRate};
            index = displaymode::preferredMode(modes.data(), modes.size(), desk, 800);
        }
        if (index < 0)
        {
            std::fprintf(stderr, "[CHOSEN, not recovered] dice::hfe::dx9rend::prepareMacFullscreenMode: "
                                 "no usable listed full-screen mode\n");
            std::fflush(stderr);
            std::abort();
        }
        const auto& chosen = modes[index];
        ::renddx9abi::logf("fullscreen switch: unlisted %ux%u@%uHz replaced by %ux%u@%uHz "
                           "[CHOSEN, not recovered]", mode.width, mode.height, mode.refreshHz,
                           chosen.width, chosen.height, chosen.refresh);
        mode.width = static_cast<unsigned short>(chosen.width);
        mode.height = static_cast<unsigned short>(chosen.height);
        mode.refreshHz = static_cast<unsigned short>(chosen.refresh);
        mode.bpp = 32;
    }
    if (!mode.multiSamples.empty())
    {
        auto& samples = mode.multiSamples.front();
        DWORD quality = 0;
        if (FAILED(b->d3d9->CheckDeviceMultiSampleType(b->adapter,
                static_cast<D3DDEVTYPE>(b->deviceType), D3DFMT_X8R8G8B8, FALSE,
                static_cast<D3DMULTISAMPLE_TYPE>(samples.type), &quality)))
            samples = {D3DMULTISAMPLE_NONE, 0};
        else
            samples.quality = (std::min)(samples.quality, quality ? quality - 1 : 0);
    }
}
#endif

#if defined(__APPLE__) || defined(BF2_LINUX_CLIENT)
// [CHOSEN, not recovered] [RETIRE-WHEN: macos-display-mode-policy] A fullscreen start asks for the
// engine's 800x600 (GSWindowSizeX/Y unset; BF2Render::init's defaults) whatever the display. When
// the display does not list that size (Apple-silicon panels list only their backing sizes), the
// device starts at displaymode::preferredMode instead - the mode a new profile takes - rather than
// at 800x600 stretched over the panel, and the host's client takes the same size. Windowed starts
// and explicit +szx/+szy keep their request (injectRequestedMode lists it). Runs after
// copyDisplayModeFrom, before the device exists. Retire with the debt above.
void fitFullscreenStartMode(void* renderer)
{
    RendDX9Base* const b = reinterpret_cast<RendDX9Base*>(renderer);
    if (!b->fullscreen || !b->d3d9)
        return;
    if (readIntSetting("GSWindowSizeX", 0) != 0 && readIntSetting("GSWindowSizeY", 0) != 0)
        return;
    const std::vector<displaymode::Mode> modes = listedAdapterModes(b);
    if (modes.empty() || displaymode::listsSize(&modes[0], modes.size(), b->modeWidth, b->modeHeight))
        return;
    D3DDISPLAYMODE desktop = {};
    if (FAILED(b->d3d9->GetAdapterDisplayMode(b->adapter, &desktop)))
        return;
    const displaymode::Mode desk = { desktop.Width, desktop.Height, desktop.RefreshRate };
    const int index = displaymode::preferredMode(&modes[0], modes.size(), desk, 800);
    if (index < 0)
        return;
    const displaymode::Mode& chosen = modes[index];
    ::renddx9abi::logf("fitFullscreenStartMode: requested %ux%u not listed by the display; starting at "
                       "%ux%u@%uHz (desktop %ux%u) [CHOSEN, not recovered]",
                       b->modeWidth, b->modeHeight, chosen.width, chosen.height, chosen.refresh,
                       desk.width, desk.height);
    b->modeWidth = static_cast<unsigned short>(chosen.width);
    b->modeHeight = static_cast<unsigned short>(chosen.height);
    b->modeRefresh = static_cast<unsigned short>(chosen.refresh);
    host::ClientHost::instance().resizeClient(static_cast<int>(chosen.width),
                                              static_cast<int>(chosen.height));
}
#endif

// PE 0x1002D040, slot +0x34: draw the ObjectDrawer's object into swap chain 1, present it, and
// return to swap chain 0. The Renderer's back-buffer reference (+0x76C) follows the chain when it
// is held. `flags` +0x14 is the clear colour. AL=1.
bool Renderer::slot_0x34(void* drawObject, const RenderFlags* flags)
{
    RendDX9Base* const base = reinterpret_cast<RendDX9Base*>(this);
    slot_0x40(1);                                                                 // +0x40
    beginScene(static_cast<const unsigned int*>(flags->renderView), 1);           // +0xC8
    if (m_backBuffer)                                                             // +0x76C
    {
        m_backBuffer->Release();
        base->swapChains[1]->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &m_backBuffer);
        selectRenderTarget(base, 0, 0, 0, 0x7FFFFFFFu);                           // sub_10005920
    }

    objectDrawerSetRenderView(m_objectDrawer, getRenderView());                   // +0x28
    if (drawObject)
    {
        objectDrawerRenderObject(m_objectDrawer, drawObject);
    }
    if (geom::g_SkinnedMeshRenderer)
        skinnedMeshRendererPathNotification();                                    // listener +0x0C

    endScene();                                                                   // +0xCC
    present(2);                                                                   // +0xD0
    slot_0x40(0);
    if (m_backBuffer)
    {
        m_backBuffer->Release();
        base->device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &m_backBuffer);   // +0x48
        selectRenderTarget(base, 0, 0, 0, 0x7FFFFFFFu);
    }
    return true;
}

// PE 0x10005C70, slot +0x40: render target 0 becomes swap chain `index`'s back buffer, and
// `index` the current chain (+0xF0). False, with the RendDX9Draw.cpp:219 log line, when the back
// buffer cannot be fetched. [CHOSEN, not recovered] placement: the attested __FILE__ is
// RendDX9Draw.cpp; the body stays with the Renderer's other slots in this TU.
bool Renderer::slot_0x40(unsigned int index)
{
    RendDX9Base* const base = reinterpret_cast<RendDX9Base*>(this);
    IDirect3DSurface9* surface = 0;
    if (FAILED(base->swapChains[index]->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &surface)))
    {
        ::renddx9abi::logf("RendDX9Draw.cpp:219 Failed to get swap chain back buffer. Chain no: %d",
                           static_cast<int>(index));                              // severity 6
        return false;
    }
    stateManagerSetRenderTarget(0, surface);                                      // StateManager +0x60
    surface->Release();
    base->currentSwapChain = index;                                               // +0xF0
    return true;
}
// +0xDC [CHOSEN, not recovered] Port addition (IRenderer.h): the adapter's desktop mode as the
// renderer's own GetAdapterDisplayMode calls see it (createD3DDeviceAndSwapChains, PE 0x1000A9C0).
bool Renderer::getDesktopMode(unsigned int& width, unsigned int& height, unsigned int& refreshHz)
{
    RendDX9Base* b = reinterpret_cast<RendDX9Base*>(this);
    D3DDISPLAYMODE mode = {};
    if (!b->d3d9 || FAILED(b->d3d9->GetAdapterDisplayMode(b->adapter, &mode)) || !mode.Width || !mode.Height)
        return false;
    width = mode.Width;
    height = mode.Height;
    refreshHz = mode.RefreshRate;
    return true;
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
