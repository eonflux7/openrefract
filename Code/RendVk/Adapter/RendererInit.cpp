// rend-rewrite M6.14, M6.18: the device side of RendDX9/RendDX9Init.cpp for the Vulkan renderer. The
// renderer opens the screen (Screen/Screen.h), which owns the Vulkan device and its swapchain, and
// releases and resets it; the rest is RendDX9InitShared.inc, as in the D3D9 build.
//
// There is no D3D9 device and no Direct3D object (M6.18): the base's d3d9 and device stay null, and
// D3D9Subset.h declares no method of either in this build, so nothing can call them.
//
// What differs from the D3D9 side:
// - Device creation opens the screen with the present parameters' size and vsync. There is one
//   adapter, the screen's GPU, and no additional swap chains. The thread's x87 control word is set to
//   single precision as Direct3D 9 sets it for a device created without D3DCREATE_FPU_PRESERVE.
// - The caps record is our own: a Shader Model 3 class GPU (the values DXVK reports, which the D3D9
//   stand-in reported until M6.18), with the adapter's identity and memory taken from the screen's GPU.
//   It steers the retail layer's choices only; nothing draws through D3D9.
// - A reset (vsync, a display-mode change) resets the screen; no device is ever lost, so
//   handleLostDevice only brackets the reset with the listeners' lost and reset calls, as the D3D9
//   side does for a ready device.
// - The display-mode probes draw nothing and find nothing: D3D9 multisampling and alpha to coverage
//   are off, since the native anti-aliasing (M6.4) replaces them.
// Design: docs/subsystems/renderer/progress/m6/14-device.md, m6/18-link.md.

#include "../../BF2/RendDX9/RendDX9InitShared.inc"

#include "../Screen/Screen.h"
#include "../Texture/Formats.h"
#include "../Texture/Texture.h"

#include <cstdint>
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

// The capabilities the retail layer reads: a Shader Model 3 class GPU, with the values DXVK reports
// for one (the D3D9 stand-in's until M6.18, so the renderer's choices are unchanged). D3D9Subset.h
// names few of the flags, so the masks are given as numbers.
void fillCaps(D3DCAPS9& caps)
{
    std::memset(&caps, 0, sizeof(caps));
    caps.DeviceType = D3DDEVTYPE_HAL;
    caps.Caps2 = 0x60120000u;
    caps.Caps3 = 0x000003A0u;
    caps.PresentationIntervals = 0x8000000Fu;
    caps.CursorCaps = 0x00000001u;
    caps.DevCaps = 0x001BBFF0u;
    caps.PrimitiveMiscCaps = 0x001FCDF2u;
    caps.RasterCaps = 0x0F732191u;
    caps.ZCmpCaps = 0x000000FFu;
    caps.SrcBlendCaps = 0x00003FFFu;
    caps.DestBlendCaps = 0x00003FFFu;
    caps.AlphaCmpCaps = 0x000000FFu;
    caps.ShadeCaps = 0x00084208u;
    caps.TextureCaps = 0x0001EC05u;
    caps.TextureFilterCaps = 0x07030700u;
    caps.CubeTextureFilterCaps = 0x07030700u;
    caps.VolumeTextureFilterCaps = 0x07030700u;
    caps.TextureAddressCaps = 0x0000003Fu;
    caps.VolumeTextureAddressCaps = 0x0000003Fu;
    caps.LineCaps = 0x0000003Fu;
    caps.MaxTextureWidth = 0x00004000u;
    caps.MaxTextureHeight = 0x00004000u;
    caps.MaxVolumeExtent = 0x00000800u;
    caps.MaxTextureRepeat = 0x00002000u;
    caps.MaxTextureAspectRatio = 0x00004000u;
    caps.MaxAnisotropy = 0x00000010u;
    caps.MaxVertexW = 1e10f;
    caps.GuardBandLeft = -32768.0f;
    caps.GuardBandTop = -32768.0f;
    caps.GuardBandRight = 32768.0f;
    caps.GuardBandBottom = 32768.0f;
    caps.StencilCaps = 0x000000FFu;
    caps.FVFCaps = 0x00100008u;
    caps.TextureOpCaps = 0x03FFFFFFu;
    caps.MaxTextureBlendStages = 0x00000008u;
    caps.MaxSimultaneousTextures = 0x00000008u;
    caps.VertexProcessingCaps = 0x0000017Bu;
    caps.MaxActiveLights = 0x00000008u;
    caps.MaxUserClipPlanes = 0x00000006u;
    caps.MaxVertexBlendMatrices = 0x00000004u;
    caps.MaxPointSize = 256.0f;
    caps.MaxPrimitiveCount = 0x00555555u;
    caps.MaxVertexIndex = 0x00FFFFFFu;
    caps.MaxStreams = 0x00000010u;
    caps.MaxStreamStride = 0x000001FCu;
    caps.VertexShaderVersion = 0xFFFE0300u;
    caps.MaxVertexShaderConst = 0x00000100u;
    caps.PixelShaderVersion = 0xFFFF0300u;
    caps.PixelShader1xMaxValue = 8.0f;
    caps.DevCaps2 = 0x00000051u;
    caps.NumberOfAdaptersInGroup = 0x00000001u;
    caps.DeclTypes = 0x000003FFu;
    caps.NumSimultaneousRTs = 0x00000004u;
    caps.StretchRectFilterCaps = 0x03000300u;
    caps.VS20Caps.Caps = 0x00000001u;
    caps.VS20Caps.DynamicFlowControlDepth = 0x00000018u;
    caps.VS20Caps.NumTemps = 0x00000020u;
    caps.VS20Caps.StaticFlowControlDepth = 0x00000004u;
    caps.PS20Caps.Caps = 0x0000001Fu;
    caps.PS20Caps.DynamicFlowControlDepth = 0x00000018u;
    caps.PS20Caps.NumTemps = 0x00000020u;
    caps.PS20Caps.StaticFlowControlDepth = 0x00000004u;
    caps.PS20Caps.NumInstructionSlots = 0x00000200u;
    caps.VertexTextureFilterCaps = 0x03000300u;
    caps.MaxVShaderInstructionsExecuted = 0xFFFFFFFFu;
    caps.MaxPShaderInstructionsExecuted = 0xFFFFFFFFu;
    caps.MaxVertexShader30InstructionSlots = 0x00008000u;
    caps.MaxPixelShader30InstructionSlots = 0x00008000u;
}

// What Direct3D 9 does to the calling thread's x87 control word when a device is created without
// D3DCREATE_FPU_PRESERVE: single precision, round to nearest, all exceptions masked. The client
// relies on it: its arithmetic is rounded to 24 bits from then on (Platform/X87Compat.h), and results
// such as the Swiff viewport's height depend on it.
void setSinglePrecisionFpu()
{
#if defined(__i386__) || defined(__x86_64__)
    uint16_t control = 0;
    __asm__ __volatile__("fnstcw %0" : "=m"(control));
    control = static_cast<uint16_t>((control & 0xF0C0u) | 0x003Fu);
    __asm__ __volatile__("fldcw %0" : : "m"(control));
    ::renddx9abi::logf("createD3DDevice: x87 control word set to single precision (no FPU_PRESERVE)");
#endif
}

const unsigned int kFpuPreserve = 0x02u;   // D3DCREATE_FPU_PRESERVE

} // anonymous namespace

// No Direct3D object: the base's d3d9 stays null.
void createDirect3D(void* renderer)
{
    baseOf(renderer)->d3d9 = 0;
    ::renddx9abi::logf("RendDX9_base_ctor: no Direct3D object (the Vulkan renderer)");
}

void releaseDirect3D(void*)
{
}

// The screen's depth target is D24S8 (Screen/Screen.h).
void addNativeDepthCandidate(void* renderer)
{
    baseOf(renderer)->depthFormats.push_back(D3DFMT_D24S8);
}

// The backend is the screen, opened by createD3DDevice.
bool rendererBackendAvailable(void*)
{
    return true;
}

// createDeviceCaps notes the screen GPU's memory.
void noteDeviceTextureMemory(void*)
{
}

// Whether the renderer can make a texture of D3D9 format `format`: whether the format has a GPU
// format. The answer only steers the light manager's shadow-map format choice, which the Vulkan
// renderer does not draw with.
bool deviceCapsSupportsTextureFormat(unsigned int format)
{
    ::rendvk::gfx::Format gpu;
    ::rendvk::gfx::Swizzle swizzle;
    return ::rendvk::texture::gpuFormat(format, gpu, swizzle);
}

bool deviceCapsSupportsCubeTextureFormat(unsigned int format)
{
    return deviceCapsSupportsTextureFormat(format);
}

// Nothing is bound: there is no D3D9 device.
bool rendererNullSetResources(void*)
{
    return true;
}

void destroyDeviceCaps()
{
    if (void* const caps = g_deviceCaps)
    {
        g_deviceCaps = 0;
        ::renddx9abi::engineFree(caps);
    }
}

// Opens the screen on the window. The present parameters are built as in the D3D9 build; the back
// buffer takes the window's size when windowed.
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
    if (!(b->behaviorFlags & kFpuPreserve))
        setSinglePrecisionFpu();
    return true;
}

// The caps record the renderer reads: our capabilities (fillCaps), the screen GPU's identity, its
// family as the D3D9 build classifies it, and its memory in MB (also the base's +0x08C).
bool createDeviceCaps(void* renderer)
{
    RendDX9Base* b = baseOf(renderer);
    DeviceCaps* dc = static_cast<DeviceCaps*>(::renddx9abi::engineAlloc(sizeof(DeviceCaps)));
    if (!dc)
        return false;
    std::memset(dc, 0, sizeof(*dc));
    fillCaps(dc->caps);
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

// Closes the screen, which destroys the Vulkan device.
bool rendererReleaseD3DDevice(void*)
{
    ::rendvk::texture::logUploads();   // M6.16
    ::rendvk::screen::close();
    return true;
}

// Resets the screen to the present parameters: its depth target at the back buffer's size, the
// present mode.
bool resetDevice(void* renderer)
{
    RendDX9Base* const b = baseOf(renderer);
    const bool reset = ::rendvk::screen::reset(screenDesc(b));
    // Logged when the result changes: the inactive-window loop resets every 100 ms.
    uint32_t width = 0, height = 0;
    ::rendvk::screen::size(width, height);
    const unsigned state[] = {width, height, b->modeWidth, b->modeHeight, b->modeRefresh, b->fullscreen, b->vsync,
                              reset ? 1u : 0u};
    static unsigned last[sizeof(state) / sizeof(state[0])] = {};
    if (std::memcmp(state, last, sizeof(state)) != 0)
        ::renddx9abi::logf("resetDevice: back buffer %ux%u, mode %ux%u@%uHz, fullscreen=%u vsync=%u%s", width, height,
                           state[2], state[3], state[4], state[5], state[6], reset ? "" : " (the screen refused)");
    std::memcpy(last, state, sizeof(state));
    return reset;
}

// The device is never lost: the listeners are told the resources are lost, the screen is reset and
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
