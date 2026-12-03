// rend-rewrite M6.14: the device side of RendDX9/RendDX9Init.cpp for the Vulkan renderer. The
// renderer opens the screen (Screen/Screen.h), which owns the Vulkan device and its swapchain, and
// releases and resets it; the rest is RendDX9InitShared.inc, as in the D3D9 build.
//
// The D3D9 layer that the managers still build on (the state, effect, texture, buffer and shader
// managers, until M6.15 to M6.17) keeps a D3D9 device: the stand-in's (D3D9Off/D3D9Off.h), created
// here after the screen and holding its resources on the screen's device. It presents nothing.
//
// What differs from the D3D9 side:
// - Device creation opens the screen with the present parameters' size and vsync, then creates the
//   stand-in's device. There is one adapter, the screen's GPU, and no additional swap chains.
// - The caps record keeps the D3D9 layer's capabilities (the stand-in's GetDeviceCaps, which that
//   layer reads), with the adapter's identity and memory taken from the screen's GPU.
// - A reset (vsync, a display-mode change) resets the screen and then the stand-in's device; no
//   device is ever lost, so handleLostDevice only brackets the reset with the listeners' lost and
//   reset calls, as the D3D9 side does for a ready device.
// - The display-mode probes draw nothing and find nothing: D3D9 multisampling and alpha to coverage
//   are off, since the native anti-aliasing (M6.4) replaces them.
// Design: docs/rend-rewrite/progress/m6/14-device.md.

#include "../../BF2/RendDX9/RendDX9InitShared.inc"

#include "../Screen/Screen.h"
#include "../Texture/Texture.h"

#include <cstdio>
#include <cstring>

namespace dice {
namespace hfe {
namespace dx9rend {

namespace {

// The screen's description from the present parameters: the window the device is created on, the
// back buffer's size (0 when windowed: the window's), and vsync.
::rendvk::screen::Desc screenDesc(const RendDX9Base* b)
{
    ::rendvk::screen::Desc desc;
    desc.window = b->pp.hDeviceWindow;
    desc.width = b->pp.BackBufferWidth;
    desc.height = b->pp.BackBufferHeight;
    desc.vsync = b->pp.PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE;
    return desc;
}

// The screen's GPU as a D3D9 adapter identifier.
D3DADAPTER_IDENTIFIER9 adapterIdentifier()
{
    D3DADAPTER_IDENTIFIER9 id;
    std::memset(&id, 0, sizeof(id));
    const ::rendvk::gfx::AdapterInfo& gpu = ::rendvk::device()->adapter();
    std::snprintf(id.Driver, sizeof(id.Driver), "rend-vk");
    std::snprintf(id.Description, sizeof(id.Description), "%s", gpu.name);
    std::snprintf(id.DeviceName, sizeof(id.DeviceName), "\\\\.\\DISPLAY1");
    id.VendorId = gpu.vendorId;
    id.DeviceId = gpu.deviceId;
    id.DriverVersion.QuadPart = gpu.driverVersion;
    id.WHQLLevel = 1;
    return id;
}

} // anonymous namespace

// Opens the screen on the window and creates the stand-in's D3D9 device on it. The present
// parameters are built as in the D3D9 build; the back buffer takes the window's size when windowed.
bool createD3DDevice(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);
    b->adapter = 0;
    buildPresentParameters(renderer);

    if (!::rendvk::screen::open(screenDesc(b)))
    {
        initDeviceError(485, "Failed to create d3d device. Unknown cause. ");
        return false;
    }
    b->adapterInfo.push_back(adapterIdentifier());

    const HRESULT hr = b->d3d9->CreateDevice(b->adapter, static_cast<D3DDEVTYPE>(b->deviceType),
                                             reinterpret_cast<HWND>(b->windows[0]), b->behaviorFlags,
                                             &b->pp, &b->device);
    if (hr != D3D_OK)
    {
        initDeviceError(538, "Failed to create d3d device. Unknown cause. ", hr);
        return false;
    }
    return true;
}

// The caps record the renderer and the D3D9 layer read: the D3D9 layer's capabilities, the screen
// GPU's identity, its family as the D3D9 build classifies it, and its memory in MB (also the
// base's +0x08C, which initializeD3DSubsystems first took from the stand-in).
bool createDeviceCaps(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);
    if (!b->d3d9)
        return false;

    DeviceCaps* dc = static_cast<DeviceCaps*>(::renddx9abi::engineAlloc(sizeof(DeviceCaps)));
    if (!dc)
        return false;
    dc->d3d9 = b->d3d9;
    b->d3d9->AddRef();
    b->d3d9->GetDeviceCaps(0, static_cast<D3DDEVTYPE>(b->deviceType), &dc->caps);
    g_deviceCaps = dc;

    dc->adapter = b->adapterInfo[0];
    dc->gpuFamily = classifyGpu(dc->adapter);
    b->opaque08C = static_cast<unsigned int>(::rendvk::device()->adapter().localMemory >> 20);
    dc->unknown584 = b->opaque08C;

    ::renddx9abi::logf("createDeviceCaps: VendorId=0x%04X DeviceId=0x%04X \"%s\" -> gpuFamily=%d, %u MB",
                       dc->adapter.VendorId, dc->adapter.DeviceId, dc->adapter.Description, dc->gpuFamily,
                       dc->unknown584);
    return true;
}

// Releases the stand-in's device (every reference, as the D3D9 side drains them), then closes the
// screen, which destroys the Vulkan device.
bool rendererReleaseD3DDevice(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    for (std::vector<IDirect3DSwapChain9*>::iterator it = b->swapChains.begin(); it != b->swapChains.end(); ++it)
        (*it)->Release();

    ULONG remaining = b->device->Release();
    const bool first = remaining == 0;
    while (remaining)
        remaining = b->device->Release();
    if (!first)
        ::renddx9abi::logf("rendererReleaseD3DDevice: the D3D9 device was still referenced elsewhere; released "
                           "every reference");
    ::rendvk::texture::logUploads();   // M6.16
    ::rendvk::screen::close();
    return first;
}

// Resets the screen to the present parameters (its depth target at the back buffer's size, the
// present mode), then the stand-in's device, which takes the new back buffer size and binds the new
// depth target as its automatic depth surface.
bool resetDevice(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    if (!::rendvk::screen::reset(screenDesc(b)))
        return false;
    const HRESULT hr = b->device->Reset(&b->pp);
    // Logged when the result changes: the inactive-window loop resets every 100 ms.
    uint32_t width = 0, height = 0;
    ::rendvk::screen::size(width, height);
    const unsigned state[] = {width, height, b->modeWidth, b->modeHeight, b->modeRefresh, b->fullscreen, b->vsync,
                              hr == D3D_OK ? 1u : 0u};
    static unsigned last[sizeof(state) / sizeof(state[0])] = {};
    if (std::memcmp(state, last, sizeof(state)) != 0)
        ::renddx9abi::logf("resetDevice: back buffer %ux%u, mode %ux%u@%uHz, fullscreen=%u vsync=%u%s", width, height,
                           state[2], state[3], state[4], state[5], state[6],
                           hr == D3D_OK ? "" : " (the D3D9 device refused)");
    std::memcpy(last, state, sizeof(state));
    return hr == D3D_OK;
}

// The device is never lost: the listeners are told the resources are lost, the device is reset and
// they are told it was reset, as the D3D9 side does for a device that is ready.
bool handleLostDevice(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    listBroadcastLost(b->deviceLostList);
    if (!resetDevice(renderer))
        return false;
    listBroadcastReset(b->deviceLostList);
    return true;
}

// No D3D9 multisampling: the probe's draw finds no blended edge, so a multisampled mode the host
// asked for (its display mode's multisample list) is disabled, as the D3D9 side does when its
// probe finds none.
void rendererProbeMultisample(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    if (!b->renderView2)
        return;
    if (multiSampleListActive(b))
        b->disableMultisample = 1;
}

// No alpha to coverage: the renderer is told it has none, and the state codes keep their defaults.
void rendererProbeTransparencyAA(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    if (!b->renderView2)
        return;
    b->hasAlphaToCoverage = 0;
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice
