// Renderer scene begin/end, presentation and the screenshot capture: the device side. The
// statistics and the screenshot request are RendDX9DrawShared.inc, which the Vulkan renderer's
// adapter shares (rend-rewrite M6.14, RendVk/Adapter/RendererDraw.cpp).

#include "RendDX9DrawShared.inc"

#ifdef BF2_IMAGE_RENDDX9

namespace dice {
namespace hfe {
namespace dx9rend {

namespace {

const char* presentErrorDescription(HRESULT result)
{
#if defined(_WIN32)
    return ::DXGetErrorDescription9A(result);
#else
    // [CHOSEN, not recovered] DXErr9 is a Windows SDK library; native diagnostics retain HRESULT.
    static char description[32];
    std::snprintf(description, sizeof(description), "HRESULT 0x%08X",
                  static_cast<unsigned int>(result));
    return description;
#endif
}

} // anonymous namespace

// Presents the active swap chain. Mode 3 only marks it presented; mode 2 uses default flags.
// Device loss and driver errors attempt restoration but still fail this frame; only
// device loss clears in-scene state. Retry policy depends on the HRESULT and spin flag.
// PE 0x10005AE0.
bool rendererPresent(unsigned int mode)
{
    RendDX9Base* b = base();
    if (b->framePresented)                                       // +0x101
        return false;
    if (mode == 3)
    {
        b->framePresented = 1;
        return true;
    }
    if (mode == 2)
    {
        mode = b->presentAsync;                                  // +0x3AC
        // [CHOSEN, not recovered] https://github.com/kr4uzi/OpenBF2/issues/41: while a level loads
        // (LoadStat's callback is registered, GameLogic::beginLoadStats .. unregisterLoadCallback),
        // present as with renderer.presentAsync: D3DPRESENT_DONOTWAIT. Retail repaints the loading
        // screen on every effect load (shaderLoadingEvent, outside LoadStat's 1/30 s throttle),
        // ~1,700 presents per level; with vsync each blocking Present waited for a free back buffer,
        // so the load ran at the display's refresh rate. A busy device answers WASSTILLDRAWING; the
        // retail handling below keeps the frame and presents it at the next beginScene, which skips
        // that event's draw, so every drawn loading frame (the first and the last included) still
        // reaches the screen. Per backend: D3D9 (Windows) answers busy while its present queue is
        // full; the Metal device (macOS) acquires the drawable off the main thread and is busy until
        // one is free and the previous frame was shown; DXVK Native (Linux) ignores the flag and
        // presents as before. Presents outside a level load are unchanged.
        if (loadStat && loadStat->m_loadCallback)
            mode |= 1;                                           // D3DPRESENT_DONOTWAIT
    }

    IDirect3DSwapChain9* chain = b->swapChains[b->currentSwapChain];   // +0xE4[+0xF0]

#if defined(BF2_LINUX_CLIENT)
    bf2LinuxCaptureBeforePresent(chain);
#endif
    HRESULT hr = chain->Present(0, 0, 0, 0, mode);
    while (hr)
    {
        if (hr == static_cast<HRESULT>(0x88760868))            // D3DERR_DEVICELOST
        {
            b->inScene = 0;                                     // 0x10005C55, then falls through
            handleLostDevice(b);                                // result discarded
            return false;
        }
        if (hr == static_cast<HRESULT>(0x88760827))            // D3DERR_DRIVERINTERNALERROR
        {
            handleLostDevice(b);
            return false;
        }
        if (hr == static_cast<HRESULT>(0x8876021C))            // D3DERR_WASSTILLDRAWING
        {
            if (!b->presentSpinIfBusy)                          // +0x3AD
                return false;
        }
        else if (hr != static_cast<HRESULT>(0x8876086C)        // D3DERR_INVALIDCALL
              && hr != static_cast<HRESULT>(0x8876017C)        // D3DERR_OUTOFVIDEOMEMORY
              && hr != static_cast<HRESULT>(0x8007000E))       // E_OUTOFMEMORY
        {
            ::renddx9abi::Debug diagnostic(DebugTypeError, kDrawFile, 200, "");
            const char* const description = presentErrorDescription(hr);
            diagnostic << "Present returned unknown error.  " << description;
        }
        chain = b->swapChains[b->currentSwapChain];
        hr = chain->Present(0, 0, 0, 0, mode);
        if (!hr)
            break;
    }

    b->framePresented = 1;
    return true;
}


// Begins a frame, rolls statistics, and optionally clears color/depth/stencil.
// A null clearRgb selects base defaults, currently black from zero-initialized storage.
// PE 0x100059A0. The render-target flush is the recovered StateManager body at 0x10026240.
bool rendererBeginScene(const unsigned int* clearRgb, bool doClear)
{
    RendDX9Base* b = base();
    if (!b->framePresented)
    {
        if (!static_cast<IRenderer*>(g_rendererBase)->present(2))
            return false;
        b->framePresented = 1;
    }

    statsBeginFrame();

    if (device()->BeginScene() < 0)
    {
        ::renddx9abi::Debug(DebugTypeError, kDrawFile, 86, "") << "Failed to begin scene";
        return false;
    }
    ++b->frameOrdinal;                                           // +0x104

    if (doClear)
    {
        unsigned int colour;
        if (clearRgb)
            colour = (clearRgb[2] & 0xFF)
                   | ((clearRgb[1] & 0xFF) << 8)
                   | ((clearRgb[0] & 0xFF) << 16);
        else
            colour = (*reinterpret_cast<unsigned int*>(statsByte(b, 920)) & 0xFF)
                   | (static_cast<unsigned int>(*statsByte(b, 916)) << 8)
                   | (static_cast<unsigned int>(*statsByte(b, 912)) << 16);
        flushRenderTargetsSeam();
        device()->Clear(0, 0, 7, colour, 1.0f, 0);
    }

    b->inScene = 1;                                              // +0x100
    return true;
}


namespace {

// PE 0x10005200 - the screenshot capture. Copies swap chain 0's back buffer into an A8R8G8B8
// scratch surface of the back-buffer size and writes it twice, as <name>.png and <name>.jpg under
// the home directory: <screenDumpPath>/<requested name>, or the next free screenNNN. The
// file-manager open of the .png creates the directory. As shipped, no call's result is checked.
void rendererCaptureScreen(RendDX9Base* b)
{
    // [CHOSEN, not recovered] Retail fix "Screenshots are saved opaque instead of with the back
    // buffer's alpha" (docs/retail-fixes.md), first made for Linux under issue #36: retail
    // (0x1000521A) stages an A8R8G8B8 copy, so the .png keeps the back buffer's alpha. That alpha
    // is render-pass data, not transparency: the High terrain's low-detail pass leaves the
    // dynamic-shadow term in it, and the shadowed terrain came out as holes in the image.
    const D3DFORMAT captureFormat = D3DFMT_X8R8G8B8;
    IDirect3DSurface9* capture = 0;
    b->device->CreateOffscreenPlainSurface(b->pp.BackBufferWidth, b->pp.BackBufferHeight,
                                           captureFormat, D3DPOOL_SCRATCH, &capture, 0);   // +0x90
    IDirect3DSurface9* backBuffer = 0;
    b->swapChains[0]->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backBuffer);               // +0x14
    D3DXLoadSurfaceFromSurface(capture, 0, 0, backBuffer, 0, 0, D3DX_FILTER_NONE, 0);

    std::string pngName;
    std::string jpgName;
    if (b->screenDumpName.size() != 0)                                       // +0x3E0
    {
        pngName = b->screenDumpPath + "/" + b->screenDumpName;
        jpgName = pngName + ".jpg";
    }
    else
    {
        pngName = screenDumpNextName(b->screenDumpPath);
        jpgName = pngName + ".jpg";
    }
    pngName += ".png";
    if (::renddx9abi::HostStream* const stream = ::dice::hfe::fileManager->open(
            pngName, static_cast<::renddx9abi::HostFileMode>(3),
            static_cast<::renddx9abi::HostFileAccess>(2), 0))                // +0x18
        stream->release();

    static const std::string home("@HOME@");                                // 0x1023B654
    if (pngName.find(home.c_str(), 0, home.size()) == 0)
        pngName.erase(0, home.size());
    if (jpgName.find(home.c_str(), 0, home.size()) == 0)
        jpgName.erase(0, home.size());

    const std::string pngPath = ::dice::hfe::fileManager->getHomeSubstitution() + pngName;  // +0x48
    D3DXSaveSurfaceToFileA(pngPath.c_str(), D3DXIFF_PNG, capture, 0, 0);
    const std::string jpgPath = ::dice::hfe::fileManager->getHomeSubstitution() + jpgName;
    D3DXSaveSurfaceToFileA(jpgPath.c_str(), D3DXIFF_JPG, capture, 0, 0);
    backBuffer->Release();
    capture->Release();
}

} // anonymous namespace

// Ends the scene, clears frame flags and handles pending screenshot capture.
// PE 0x10005640.
bool rendererEndScene()
{
    RendDX9Base* b = base();
    if (!b->inScene)
        return false;

    // PE 0x10005659: dword_10247C58, the GeomMisc DebugTextWriterManager, draws its writers'
    // queued text before EndScene (manager slot +0x18).
    if (geom::g_DebugTextWriterManager)
        geom::debugTextWriterManagerDraw(geom::g_DebugTextWriterManager);

    if (device()->EndScene() < 0)
    {
        ::renddx9abi::Debug diagnostic(DebugTypeError, kDrawFile, 130, "");
        const bool inScene = b->inScene != 0;
        diagnostic << "Failed to end scene: FrameInProgress " << inScene;
        return false;
    }

    // PE 0x100056F3..0x10005711
    const bool capture = b->screenDumpRequest != 0;                         // +0x3E8
    b->framePresented = 0;
    b->inScene = 0;
    if (capture)
    {
        rendererCaptureScreen(b);
        b->screenDumpRequest = 0;
    }
    return true;
}
} // namespace dx9rend
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
