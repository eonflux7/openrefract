// D3D device creation and caps, device release and reset, and the display-mode probes: the device
// side of the renderer's initialization. The rest is RendDX9InitShared.inc, which the Vulkan
// renderer's adapter shares (rend-rewrite M6.14, RendVk/Adapter/RendererInit.cpp).

#include "RendDX9InitShared.inc"

#ifdef BF2_IMAGE_RENDDX9

namespace dice {
namespace hfe {
namespace dx9rend {

// Creates the fullscreen device, retrying only D3DERR_NOTAVAILABLE without PUREDEVICE.
// PE 0x1000A780.
bool createPrimaryD3DDevice(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);

    // Keep the window-info query even though the result is unused.
#if defined(_WIN32)
    // shipped defect: cbSize is never initialized before GetWindowInfo.
    WINDOWINFO pwi;
    ::GetWindowInfo(reinterpret_cast<HWND>(b->windows[0]), &pwi);
#else
    // [CHOSEN, not recovered] Native hosts omit the unused Win32 window-info query.
#endif

    HRESULT hr = b->d3d9->CreateDevice(b->adapter,
                                       static_cast<D3DDEVTYPE>(b->deviceType),
                                       reinterpret_cast<HWND>(b->windows[0]),
                                       b->behaviorFlags,
                                       &b->pp,
                                       &b->device);

    if (hr != D3D_OK)
    {
        // exactly ONE error IS retried, AND exactly ONE BIT IS cleared. The original tests
        // `v2 != -2005530518`, which is D3DERR_NOTAVAILABLE - and on that one error
        // retries with `behaviourFlags & 0xFFFFFFEF`, i.e. D3DCREATE_PUREDEVICE (0x10) removed.
        // Any other HRESULT is fatal at RendDX9Init.cpp:485.
        if (hr != D3DERR_NOTAVAILABLE)
        {
            initDeviceError(485, "Failed to create d3d device. Unknown cause. ", hr);
            return false;
        }

        hr = b->d3d9->CreateDevice(b->adapter,
                                   static_cast<D3DDEVTYPE>(b->deviceType),
                                   reinterpret_cast<HWND>(b->windows[0]),
                                   b->behaviorFlags & 0xFFFFFFEFu,
                                   &b->pp,
                                   &b->device);
        if (hr != D3D_OK)
        {
            initDeviceError(494, "Failed to create d3d device. Unknown cause. ", hr);
            return false;
        }
    }

    // GetSwapChain is IDirect3DDevice9 vtable +56 (slot 14). The original checks `>= 0`, i.e.
    // succeeded, not `== D3D_OK`.
    IDirect3DSwapChain9* swapChain = 0;
    if (FAILED(b->device->GetSwapChain(0, &swapChain)))
    {
        initDeviceError(504, "Failed to get swap chain 0 ptr.");
        return false;
    }

    // sub_1000C630(&swapChain) - push_back onto the swap-chain list (retail base+0xE0; the shipped
    // caller does `lea ecx,[esi+0E0h]`). Renderer::present indexes this list by currentSwapChain,
    // so leaving it empty is a null dereference the first time the menu presents - which is
    // exactly the crash a retail run hit.
    swapChainVectorPushBack(b, swapChain);
    g_primarySwapChain = swapChain;

    return true;
}


// Creates the primary device and swap chain, plus a chain for each extra window.
// Windowed mode uses the desktop back-buffer format and validates the depth/format pair.
// PE 0x1000A9C0.
bool createD3DDeviceAndSwapChains(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);

    // IDirect3D9::GetAdapterDisplayMode - vtable +32, slot 8.
    D3DDISPLAYMODE desktop;
    if (FAILED(b->d3d9->GetAdapterDisplayMode(0, &desktop)))
    {
        initDeviceError(517, "Failed to get desktop mode.");
        return false;
    }

    // The desktop format becomes the back-buffer format. This deliberately overwrites what
    // buildPresentParameters derived from the bpp.
    b->pp.BackBufferFormat = desktop.Format;

    // IDirect3D9::CheckDeviceType - vtable +36, slot 9. AdapterFormat and BackBufferFormat are both
    // the desktop's here, and bWindowed is true.
    HRESULT hr = b->d3d9->CheckDeviceType(b->adapter,
                                          static_cast<D3DDEVTYPE>(b->deviceType),
                                          desktop.Format,
                                          desktop.Format,
                                          TRUE);
    if (hr != D3D_OK)
    {
        if (hr == D3DERR_NOTAVAILABLE)
            initDeviceError(526, "Failed to find valid format for windowed mode.");
        else
            initDeviceError(528, "Unknown error in d3d init.");
        return false;
    }

    // The same CreateDevice and the same single puredevice retry as the fullscreen path, with its
    // own pair of line numbers.
    hr = b->d3d9->CreateDevice(b->adapter,
                               static_cast<D3DDEVTYPE>(b->deviceType),
                               reinterpret_cast<HWND>(b->windows[0]),
                               b->behaviorFlags,
                               &b->pp,
                               &b->device);
    if (hr != D3D_OK)
    {
        if (hr != D3DERR_NOTAVAILABLE)
        {
            initDeviceError(538, "Failed to create d3d device. Unknown cause. ", hr);
            return false;
        }

        hr = b->d3d9->CreateDevice(b->adapter,
                                   static_cast<D3DDEVTYPE>(b->deviceType),
                                   reinterpret_cast<HWND>(b->windows[0]),
                                   b->behaviorFlags & 0xFFFFFFEFu,
                                   &b->pp,
                                   &b->device);
        if (hr != D3D_OK)
        {
            initDeviceError(547, "Failed to create d3d device. Unknown cause. ", hr);
            return false;
        }
    }

    // IDirect3DDevice9::GetSwapChain - vtable +56, slot 14.
    IDirect3DSwapChain9* swapChain0 = 0;
    if (FAILED(b->device->GetSwapChain(0, &swapChain0)))
    {
        initDeviceError(557, "Failed to get swap chain 0 ptr.");
        return false;
    }
    swapChainVectorPushBack(b, swapChain0);     // see createPrimaryD3DDevice's note
    g_primarySwapChain = swapChain0;

    // One additional swap chain per remaining window. i starts at 1 - swap chain 0 belongs to the
    // window the device was created against.
    for (unsigned int i = 1; i < static_cast<unsigned int>(b->windows.size()); ++i)
    {
        b->pp.hDeviceWindow = reinterpret_cast<HWND>(b->windows[i]);

        // IDirect3DDevice9::CreateAdditionalSwapChain - vtable +52, slot 13.
        IDirect3DSwapChain9* extra = 0;
        HRESULT chainHr = b->device->CreateAdditionalSwapChain(&b->pp, &extra);
        if (chainHr != D3D_OK)
        {
            initDeviceError(568, "Failed to create additional swap chains. ", chainHr);
            return false;
        }

        // sub_1000C630 again - push the extra chain onto the same list.
        swapChainVectorPushBack(b, extra);
    }

    return true;
}


// PE 0x100017A0, allocated by 0x1000B23C. Adapter enumeration precedes construction.
bool createDeviceCaps(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);

    if (!b->d3d9)
        return false;

    DeviceCaps* dc = static_cast<DeviceCaps*>(::renddx9abi::engineAlloc(sizeof(DeviceCaps)));
    if (!dc)
        return false;

    // The constructor's own order: store the IDirect3D9, AddRef it, then fill the caps.
    dc->d3d9 = b->d3d9;
    b->d3d9->AddRef();

    // (*(vtbl+56))(d3d9, 0, base[33], this) - IDirect3D9::GetDeviceCaps(Adapter, DevType, pCaps),
    // adapter hard-coded to 0 and the device type taken from base+0x84. The caps land at `this+0`.
    b->d3d9->GetDeviceCaps(0, static_cast<D3DDEVTYPE>(b->deviceType), &dc->caps);

    g_deviceCaps = dc;

    // The first identifier is copied unguarded; a missing adapter faults in the shipped body.
    dc->adapter = b->adapterInfo[0];

    dc->gpuFamily  = classifyGpu(dc->adapter);
    if (dc->adapter.VendorId == 0x10DEu)
    {
        IDirect3DSurface9* surface = 0;
        const HRESULT hr = b->device->CreateOffscreenPlainSurface(
            1, 1, static_cast<D3DFORMAT>(0x4642564Eu), D3DPOOL_DEFAULT, &surface, 0);
        if (hr == 0 && surface)
            surface->Release();
    }
    dc->unknown584 = b->opaque08C;

    ::renddx9abi::logf("createDeviceCaps: VendorId=0x%04X DeviceId=0x%04X \"%s\" -> gpuFamily=%d, "
                       "PS=%u.%u VS=%u.%u",
                       dc->adapter.VendorId, dc->adapter.DeviceId, dc->adapter.Description,
                       dc->gpuFamily,
                       (dc->caps.PixelShaderVersion >> 8) & 0xFF, dc->caps.PixelShaderVersion & 0xFF,
                       (dc->caps.VertexShaderVersion >> 8) & 0xFF, dc->caps.VertexShaderVersion & 0xFF);
    return true;
}


// Enumerates adapters, builds presentation parameters and selects the device-creation path.
// PE 0x1000B0D0.
bool createD3DDevice(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);

    b->adapter = 0;

    for (UINT i = 0; i < b->d3d9->GetAdapterCount(); ++i)
    {
        D3DADAPTER_IDENTIFIER9 identifier;
        b->d3d9->GetAdapterIdentifier(i, 0, &identifier);
        b->adapterInfo.push_back(identifier);
    }

    buildPresentParameters(renderer);

    if (b->fullscreen)
        return createPrimaryD3DDevice(renderer);

    // Windowed mode validates against the desktop and may create additional swap chains.
    return createD3DDeviceAndSwapChains(renderer);
}


// PE 0x1000A5E0. Swap-chain pointers and the device remain stored after release.
bool rendererReleaseD3DDevice(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    for (std::vector<IDirect3DSwapChain9*>::iterator it = b->swapChains.begin();
         it != b->swapChains.end(); ++it)
        (*it)->Release();

#if defined(__APPLE__)
    // [TEMP] [CHOSEN, not recovered] [RETIRE-WHEN: rend-deinit-reftrace] BF2_METAL_REFTRACE=1
    // lists the holders of device references (Platform/Gfx/Metal/RefTrace.h); no effect otherwise.
    bf2metalRefTraceReport(b->device);
#endif
    ULONG remaining = b->device->Release();
    if (remaining)
    {
        // shipped defect: drain references owned elsewhere, then report the failed first release.
        do
        {
            remaining = b->device->Release();
        } while (remaining);
        ::renddx9abi::Debug(DebugTypeError,
            "C:\\dice\\Projects\\BF2Branches\\Patch_1_50\\Code\\BF2\\RendDX9\\RendDX9Init.cpp",
            738, "") << "Direct3DDevice release unsuccessful this must be fixed...";
    }
    return remaining == 0;
}


// Device-reset helpers and cooperative-level loop.

namespace {

// [CHOSEN, not recovered] - diagnostics only. The shipped reset returns false silently for its five
// known failure codes. The loss loop below then retries the Reset for as long as the device keeps
// answering D3DERR_DEVICENOTRESET - which is forever when some D3DPOOL_DEFAULT resource was not
// released by a listener (Reset answers D3DERR_INVALIDCALL every time). Retail never reaches that
// state; this rebuild reaches it whenever a class that owns default-pool resources has no wired
// listener yet, and then the only evidence is this line. Rate-limited (hits 1..4, then powers of
// two) because the loop spins; no control flow depends on it.
void noteResetFailure(HRESULT hr)
{
    static unsigned int hits = 0;
    ++hits;
    if (hits > 4u && (hits & (hits - 1u)) != 0u)
        return;
    ::renddx9abi::logf("resetDevice: IDirect3DDevice9::Reset failed with a known code, hr=0x%08X "
                       "(hit #%u)%s", static_cast<unsigned int>(hr), hits,
                       hr == D3DERR_INVALIDCALL
                           ? " - D3DERR_INVALIDCALL: a D3DPOOL_DEFAULT resource or an un-lost "
                             "ID3DXEffect is still alive (no listener released it)"
                           : "");
}

// [CHOSEN, not recovered] - diagnostics only (the shipped reset logs nothing). Names the mode a
// successful Reset produced: the back buffer's real size (its surface description), the mode's
// refresh rate, fullscreen, vsync and multisampling, so a resolution change from the options page
// leaves its result in the log. A Reset that repeats the last logged state (the inactive-window
// loss loop resets every 100 ms) is counted and summarised at powers of two.
void noteResetSuccess(RendDX9Base* b)
{
    struct State { unsigned w, h, refresh, fullscreen, vsync, samples; };
    static State last = { 0, 0, 0, 0, 0, 0 };
    static unsigned int repeats = 0;
    State now = { b->pp.BackBufferWidth, b->pp.BackBufferHeight, b->modeRefresh, b->fullscreen,
                  b->vsync, static_cast<unsigned>(b->pp.MultiSampleType) };
    IDirect3DSurface9* surface = 0;
    if (SUCCEEDED(b->device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &surface)) && surface)
    {
        D3DSURFACE_DESC desc;
        if (SUCCEEDED(surface->GetDesc(&desc)))
        {
            now.w = desc.Width;
            now.h = desc.Height;
        }
        surface->Release();
    }
    if (now.w == last.w && now.h == last.h && now.refresh == last.refresh &&
        now.fullscreen == last.fullscreen && now.vsync == last.vsync && now.samples == last.samples)
    {
        ++repeats;
        if ((repeats & (repeats - 1u)) == 0u)
            ::renddx9abi::logf("resetDevice: back buffer unchanged at %ux%u (%u repeated reset(s))",
                               now.w, now.h, repeats);
        return;
    }
    last = now;
    repeats = 0;
    ::renddx9abi::logf("resetDevice: back buffer %ux%u, mode %ux%u@%uHz, fullscreen=%u vsync=%u "
                       "multisample=%u",
                       now.w, now.h, static_cast<unsigned>(b->modeWidth),
                       static_cast<unsigned>(b->modeHeight), now.refresh, now.fullscreen, now.vsync,
                       now.samples);
}

} // anonymous namespace


// Resets the device with current presentation parameters. Returns true only for D3D_OK;
// expected failure codes are silent, while unknown results log the HRESULT.

bool resetDevice(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    const HRESULT hr = b->device->Reset(&b->pp);

    if (hr == D3DERR_DEVICELOST || hr == E_OUTOFMEMORY || hr == D3DERR_OUTOFVIDEOMEMORY ||
        hr == D3DERR_DRIVERINTERNALERROR || hr == D3DERR_INVALIDCALL)
    {
        noteResetFailure(hr);                           // [CHOSEN] diagnostics, see above
        return false;
    }
    if (hr == D3D_OK)
    {
        noteResetSuccess(b);                            // [CHOSEN] diagnostics, see above
        return true;
    }

    // Retail's Debug line fires on every failed attempt, and the loss loop retries without bound;
    // [CHOSEN] this mirror is rate-limited like noteResetFailure (hits 1..4, then powers of two).
    static unsigned int unknownHits = 0;
    ++unknownHits;
    if (unknownHits <= 4u || (unknownHits & (unknownHits - 1u)) == 0u)
        ::renddx9abi::logf("RendDX9Init.cpp:401 ...unknown error resetting D3D device. hr=0x%08X "
                           "(hit #%u)", static_cast<unsigned int>(hr), unknownHits);
    return false;
}


// Resets a device after notifying its listeners that resources were lost.
// Returns false while the device is lost or reports an unexpected cooperative state.
// A ready device is also reset. Failed resets retry until success or device loss;
// listeners must release all default-pool resources before reset can succeed.

bool handleLostDevice(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    DeviceLostResetList& list = b->deviceLostList;

    bool lostSent  = false;     // bl
    bool resetDone = false;     // [ebp-1]

    HRESULT hr = b->device->TestCooperativeLevel();
    if (hr == D3DERR_DEVICELOST)
        return false;

    for (;;)
    {
        if (hr != D3DERR_DEVICENOTRESET)
        {
            if (hr != D3D_OK)
                return false;
            if (resetDone)
                return true;
        }

        if (!lostSent)
        {
            listBroadcastLost(list);
            lostSent = true;
        }

        if (resetDevice(renderer))
        {
            listBroadcastReset(list);
            lostSent  = false;
            resetDone = true;
        }

        hr = b->device->TestCooperativeLevel();
        if (hr == D3DERR_DEVICELOST)
            return false;
    }
}


// Display-mode probes run after reset and require valid render targets and readback resources.
// Allocation and most D3D results are unchecked.

namespace {

// the probe's vertex declaration: one FLOAT3 position in stream 0, then D3DDECL_END
// ({0xFF, 0, unused, 0, 0, 0}). Handed to the device's CreateVertexDeclaration as it stands.
const D3DVERTEXELEMENT9 kProbeDeclaration[2] =
{
    { 0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
    D3DDECL_END()
};

// The four shader texts, byte for byte (the tabs are the source's own indentation). A position
// pass-through vertex shader in both; the multisample probe's pixel shader writes opaque white, the
// transparency-AA probe's writes white at alpha 0.5.
const char kMultisampleProbeVs[] =
    "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\tvs.1.1\t\t\t\t\n"
    "\t\t\t\t\t\t\t\t\t\t\tdcl_position0 v0\t\n"
    "\t\t\t\t\t\t\t\t\t\t\tmov oPos, v0\t\t\n"
    "\t\t\t\t\t\t\t\t\t\t\t";
const char kMultisampleProbePs[] =
    "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\tps.1.1\t\t\t\t\n"
    "\t\t\t\t\t\t\t\t\t\t\tdef c0, 1, 1, 1, 0\t\n"
    "\t\t\t\t\t\t\t\t\t\t\tmov r0, c0\t\t\t\n"
    "\t\t\t\t\t\t\t\t\t\t\t";
const char kTransparencyProbeVs[] =
    "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\tvs.1.1\t\t\t\t\t\n"
    "\t\t\t\t\t\t\t\t\t\t\t\tdcl_position0 v0\t\t\n"
    "\t\t\t\t\t\t\t\t\t\t\t\tmov oPos, v0\t\t\t\n"
    "\t\t\t\t\t\t\t\t\t\t\t\t";
const char kTransparencyProbePs[] =
    "\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\t\tps.1.1\t\t\t\t\t\n"
    "\t\t\t\t\t\t\t\t\t\t\t\tdef c0, 1,1,1,0.5\t\t\n"
    "  \t\t\t\t\t\t\t\t\t\t\tmov r0, c0\t\t\t\t\n"
    "  \t\t\t\t\t\t\t\t\t\t\t";
static_assert(sizeof(kMultisampleProbeVs) - 1 == 93,  "0x101DD530 is 93 bytes");
static_assert(sizeof(kMultisampleProbePs) - 1 == 94,  "0x101DD590 is 94 bytes");
static_assert(sizeof(kTransparencyProbeVs) - 1 == 101, "0x101DD418 is 101 bytes");
static_assert(sizeof(kTransparencyProbePs) - 1 == 103, "0x101DD480 is 103 bytes");

// A shipped probe store of a 4-byte code: `mov dword ptr [0x1023D090], imm32` and friends.
inline void storeTransparencyAACode(unsigned char (&code)[4], unsigned int value)
{
    ::memcpy(code, &value, sizeof(value));
}

inline void releaseIfSet(IUnknown* object)
{
    if (object)
        object->Release();
}

} // anonymous namespace


// PE 0x10009FF0.
// Draws a test triangle and reports a nonblack pixel outside the inclusive colour range.
// rect limits readback scanning; dumpFile optionally saves the surface. Assembly errors
// fail without cleanup, and shader bindings remain in the state-manager mirror afterward.
bool rendererRenderProbe(void* renderer, const char* vertexShader, const char* pixelShader,
                         unsigned int colourLow, unsigned int colourHigh, const float* rect,
                         const char* dumpFile)
{
    RendDX9Base* const b = baseOf(renderer);

    ID3DXBuffer* vsBuffer = 0;                                          // [ebp-8]
    ID3DXBuffer* vsErrors = 0;                                          // [ebp-0Ch]
    D3DXAssembleShader(vertexShader, static_cast<unsigned int>(::strlen(vertexShader)),
                       0, 0, 0, &vsBuffer, &vsErrors);
    if (vsErrors)
    {
        vsErrors->GetBufferPointer();                                   // 0x1000A08C, discarded
        return false;                                                   // leaks, as shipped
    }

    IDirect3DVertexShader9* vs = 0;                                     // [ebp-10h]
    b->device->CreateVertexShader(static_cast<const DWORD*>(vsBuffer->GetBufferPointer()),
                                  &vs);                                 // +0x16C,

    ID3DXBuffer* psBuffer = 0;                                          // [ebp-14h]
    ID3DXBuffer* psErrors = 0;                                          // [ebp-18h]
    D3DXAssembleShader(pixelShader, static_cast<unsigned int>(::strlen(pixelShader)),
                       0, 0, 0, &psBuffer, &psErrors);
    if (psErrors)
    {
        psErrors->GetBufferPointer();                                   // 0x1000A08C, discarded
        return false;                                                   // leaks, as shipped
    }

    IDirect3DPixelShader9* ps = 0;                                      // [ebp-1Ch]
    b->device->CreatePixelShader(static_cast<const DWORD*>(psBuffer->GetBufferPointer()),
                                 &ps);                                  // +0x1A8,

    IDirect3DVertexDeclaration9* declaration = 0;                       // [ebp-20h]
    b->device->CreateVertexDeclaration(kProbeDeclaration, &declaration);  // +0x158,

    // three FLOAT3 positions, 12-byte stride.
    const float triangle[9] =
    {
        -1.0f,  1.0f, 0.5f,
        -1.0f, -1.0f, 0.5f,
         1.0f, -1.0f, 0.5f
    };

    b->device->BeginScene();                                            // +0xA4,
    stateManagerPush();
    stateManagerSetRenderState(D3DRS_ZENABLE, 0);                       // SM +0x1C (7, 0)
    stateManagerSetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);           // SM +0x1C (0x16, 1)
    stateManagerSetVertexShader(vs);                                    // SM +0x34
    stateManagerSetPixelShader(ps);                                     // SM +0x44
    stateManagerSetVertexDeclaration(declaration);                      // SM +0x5C
    stateManagerPreDrawApply();
    b->device->Clear(0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);   // +0xAC
    b->device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, triangle, 12);   // +0x14C
    stateManagerPop();
    b->device->EndScene();                                              // +0xA8,

    // 0x1000A1C0..0x1000A1D1 - `mov eax, dword_1023D098; mov ecx, [eax+774h]` -> sub_10014950.
    IDirect3DSurface9* const target =
        textureGetLevelSurface(rendererGetHemiScratchTexture(), 0, 0x7FFFFFFFu);      // edi
    // the source is the Renderer's back-buffer reference, also read
    // through dword_1023D098 (the Renderer's reset listener fills +0x76C with GetBackBuffer).
    IDirect3DSurface9* const backBuffer = rendererBackBufferSurface();             // +0x76C
    b->device->StretchRect(backBuffer, 0, target, 0, D3DTEXF_NONE);     // +0x88

    D3DSURFACE_DESC desc;                                               // [ebp-4Ch]
    target->GetDesc(&desc);                                             // +0x30
    IDirect3DSurface9* readback = 0;                                    // [ebp-4]
    b->device->CreateOffscreenPlainSurface(desc.Width, desc.Height, D3DFMT_A8R8G8B8,
                                           D3DPOOL_SYSTEMMEM, &readback, 0);   // +0x90
    b->device->GetRenderTargetData(target, readback);                   // +0x80
    D3DLOCKED_RECT locked;                                              // [ebp-2Ch]
    readback->LockRect(&locked, 0, D3DLOCK_READONLY);                   // +0x34

    // the scan. The four rect corners are converted with the rounding
    // mode forced to truncate (`or ah, 0Ch` around each fistp), i.e. a C cast.
    const unsigned int low  = colourLow  & 0xFFFFFFu;
    const unsigned int high = colourHigh & 0xFFFFFFu;
    unsigned char found     = 0;                                        // [ebp+0Bh]
    int firstColumn = 0;                                                // [ebp+10h]
    int row         = 0;
    int lastColumn  = static_cast<int>(desc.Width);                     // ebx
    int lastRow     = static_cast<int>(desc.Height);                    // [ebp+14h]
    if (rect)
    {
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
        firstColumn = bf2x87::toIntTruncate(rect[0]);
#else
        firstColumn = static_cast<int>(rect[0]);
#endif
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
        row         = bf2x87::toIntTruncate(rect[1]);
#else
        row         = static_cast<int>(rect[1]);
#endif
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
        lastColumn  = bf2x87::toIntTruncate(rect[2]);
#else
        lastColumn  = static_cast<int>(rect[2]);
#endif
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
        lastRow     = bf2x87::toIntTruncate(rect[3]);
#else
        lastRow     = static_cast<int>(rect[3]);
#endif
    }
    if (row < lastRow)
    {
        const unsigned char* line =
            static_cast<const unsigned char*>(locked.pBits) + locked.Pitch * row;   // imul, add
        for (; row < lastRow; ++row, line += locked.Pitch)
        {
            if (found)
                break;
            for (int column = firstColumn; column < lastColumn; ++column)
            {
                if (found)
                    break;
                const unsigned int pixel =
                    reinterpret_cast<const unsigned int*>(line)[column] & 0xFFFFFFu;
                if (pixel != 0 && (pixel < low || pixel > high))       // jb / jbe - unsigned
                    found = 1;
            }
        }
    }

    readback->UnlockRect();                                             // +0x38
    if (dumpFile)
        D3DXSaveSurfaceToFileA(dumpFile, D3DXIFF_DDS, readback, 0, 0);

    target->Release();                                                  // unguarded
    releaseIfSet(vsBuffer);
    releaseIfSet(vsErrors);
    releaseIfSet(vs);
    releaseIfSet(psBuffer);
    releaseIfSet(psErrors);
    releaseIfSet(ps);
    releaseIfSet(declaration);
    releaseIfSet(readback);
    return found != 0;
}


// Detects transparency AA using the atoc format check or a rendered alpha test.
// Requires the primary viewport and a secondary view. Failed rendered probes clear the
// support flag but retain the prior vendor state codes.
// PE 0x1000A3E0.
void rendererProbeTransparencyAA(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    if (!b->renderView2)
        return;

    const HRESULT hr = b->d3d9->CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0,
                                                  D3DRTYPE_SURFACE,
                                                  static_cast<D3DFORMAT>(0x434F5441u));  // +0x28
    if (hr == D3D_OK)                                                   // `test eax, eax; jne`
    {
        g_transparencyAAState = 0xB5u;
        storeTransparencyAACode(g_transparencyAAOn, 0x434F5441u);       // 'atoc'
        storeTransparencyAACode(g_transparencyAAOff, static_cast<unsigned int>(hr));   // eax = 0
        b->hasAlphaToCoverage = 1;                                      // bl = 1
        return;
    }

    // the viewport through the first render view's +0x14 (getViewport),
    // the products stored as floats (0x101DD4F0 = 0.5, 0x101DD4EC = 0.25, 0x101DD4E8 = 0.75).
    const float* const viewport = static_cast<IRenderView*>(b->renderView)->getViewport();
    float rect[4];
    rect[0] = 1.0f;                                                     // [ebp-10h]
    rect[1] = viewport[3] * 0.5f;                                       // [ebp-0Ch]
    rect[2] = viewport[2] * 0.25f;                                      // [ebp-8]
    rect[3] = viewport[3] * 0.75f;                                      // [ebp-4]

    stateManagerPush();
    stateManagerSetRenderState(D3DRS_MULTISAMPLEANTIALIAS, FALSE);      // SM +0x1C (0xA1, 0)
    unsigned int onCode;
    ::memcpy(&onCode, g_transparencyAAOn, sizeof(onCode));              // dword [0x1023D090]
    stateManagerSetRenderState(g_transparencyAAState, onCode);          // dword [0x1023D08C]
    const bool found = rendererRenderProbe(renderer, kTransparencyProbeVs, kTransparencyProbePs,
                                           0xFFFFFFFFu, 0xFFFFFFFFu, rect, 0);
    stateManagerPop();

    if (found)
    {
        g_transparencyAAState = 0x9Au;
        storeTransparencyAACode(g_transparencyAAOn, 0x314D3241u);       // 'A2M1'
        storeTransparencyAACode(g_transparencyAAOff, 0x304D3241u);      // 'A2M0'
    }
    b->hasAlphaToCoverage = found ? 1 : 0;
}


// Compares requested multisampling with rendered edge blending.
// Force/disable flags only become set and survive later probes. Requires a first mode descriptor.
// PE 0x1000A700 (listing read: probe render with MULTISAMPLEANTIALIAS, force/disable bytes +0x514/+0x515).
void rendererProbeMultisample(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    if (!b->renderView2)
        return;

    stateManagerPush();
    stateManagerSetRenderState(D3DRS_MULTISAMPLEANTIALIAS, TRUE);       // SM +0x1C (0xA1, 1)
    const bool found = rendererRenderProbe(renderer, kMultisampleProbeVs, kMultisampleProbePs,
                                           0xFFFBFBFBu, 0xFFFFFFFFu, 0, 0);
    stateManagerPop();

    // Unguarded, as shipped: the list's first type is read even when it holds no storage.
    const bool requested = *reinterpret_cast<const int*>(b->multiSamples.data()) > 0;
    if (!requested)
    {
        if (found)
            b->forceMultisample = 1;
    }
    else if (!found)
    {
        b->disableMultisample = 1;
    }
}

// PE 0x1000B940's Direct3DCreate9 call, at the instruction after g_rendererBase is published.
void createDirect3D(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);
    b->d3d9 = ::Direct3DCreate9(D3D_SDK_VERSION);   // the original passes 0x20 == D3D_SDK_VERSION
    ::renddx9abi::logf("RendDX9_base_ctor: Direct3DCreate9(0x20) -> 0x%08X",
                       ::renddx9abi::addr(b->d3d9));
}

// PE 0x1000BC20's release of the Direct3D object.
void releaseDirect3D(void* renderer)
{
    baseOf(renderer)->d3d9->Release();              // unguarded
}

#if defined(__APPLE__) || defined(BF2_LINUX_CLIENT)
// [CHOSEN, not recovered] buildPresentParameters' native depth candidate (issue #36): D24S8 when the
// backend reports it.
void addNativeDepthCandidate(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);
    if (b->d3d9 &&
        SUCCEEDED(b->d3d9->CheckDeviceFormat(b->adapter, static_cast<D3DDEVTYPE>(b->deviceType),
            D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D24S8)))
        b->depthFormats.push_back(D3DFMT_D24S8);
}
#endif

#if !defined(_WIN32)
// [CHOSEN, not recovered] Whether the native backend's Direct3DCreate9 answered an object.
bool rendererBackendAvailable(void* renderer)
{
    return baseOf(renderer)->d3d9 != 0;
}

// [PLATFORM] [CHOSEN, not recovered] The native hosts' stand-in for the DxDiag display memory
// (initializeD3DSubsystems): the device's texture memory in MB.
void noteDeviceTextureMemory(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);
    if (b->device)
        b->opaque08C = static_cast<unsigned int>(b->device->GetAvailableTextureMem() >> 20);
}
#endif

// CheckDeviceFormat(0, HAL, X8R8G8B8, rendertarget, texture, format).
// PE 0x100013D0.
bool deviceCapsSupportsTextureFormat(unsigned int format)
{
    IDirect3D9* const d3d = deviceCaps()->d3d9;                                       // +0x580
    return d3d->CheckDeviceFormat(
        0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET,
        D3DRTYPE_TEXTURE, static_cast<D3DFORMAT>(format)) == D3D_OK;
}

// Checks a cube-texture format against the X8R8G8B8 adapter format with no usage flags. Unreachable
// in 1.50: no code or data references. Requires the published DeviceCaps object.
// PE 0x10001400.
bool deviceCapsSupportsCubeTextureFormat(unsigned int format)
{
    IDirect3D9* const d3d = deviceCaps()->d3d9;                                       // +0x580
    return d3d->CheckDeviceFormat(
        0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0,
        D3DRTYPE_CUBETEXTURE, static_cast<D3DFORMAT>(format)) == D3D_OK;
}

// PE 0x10009C20. A live device and DeviceCaps are required; accumulate every HRESULT.
// PE 0x10001120 / 0x10001140 / 0x10001150: inlined MaxStreams, texture-stage and render-target getters.
bool rendererNullSetResources(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    HRESULT result = b->device->SetVertexShader(0);
    result |= b->device->SetPixelShader(0);
    result |= b->device->SetIndices(0);
    for (unsigned int stream = 0; stream < deviceCaps()->caps.MaxStreams; ++stream)
        result |= b->device->SetStreamSource(stream, 0, 0, 0);
    for (unsigned int stage = 0; stage < deviceCaps()->caps.MaxSimultaneousTextures; ++stage)
        result |= b->device->SetTexture(stage, 0);
    for (unsigned int target = 1; target < deviceCaps()->caps.NumSimultaneousRTs; ++target)
        result |= b->device->SetRenderTarget(target, 0);
    return result >= 0;
}

// PE 0x10001090 and the inline destruction at 0x1000B0A3..0x1000B0BD.
// [CHOSEN, not recovered] Owner-TU seam around the destructor and heap free.
void destroyDeviceCaps()
{
    if (DeviceCaps* const caps = static_cast<DeviceCaps*>(g_deviceCaps))
    {
        caps->d3d9->Release();
        g_deviceCaps = 0;
        ::renddx9abi::engineFree(caps);
    }
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
