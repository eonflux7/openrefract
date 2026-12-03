// rend-rewrite M6.18: the state manager for the Vulkan renderer (RendDX9/StateManager.cpp in the
// D3D9 build). The D3D9 state manager mirrors render, sampler and stream state and issues it to the
// D3D9 device before each draw; this build has no D3D9 device and nothing draws through D3D9, so
// there is no state to mirror. The native draw halves take their state per draw (M6.15).
//
// What remains is what callers can observe:
// - The push and pop bracket's depth, which renderFrame checks once a frame
//   (stateManagerIsFullyRestored) and Renderer slot +0xB8 collapses (stateManagerForceRestore).
// - The device-lost listener subobject that Renderer slot +0xB8 drives: it has nothing to release or
//   restore.
// - The state setters, which have nothing to set and return.
// - The D3D9 draws and the clear, which a D3D9 path still reaches only when it was not ported (the
//   debug drawers, decision 9): each logs once per method and draws nothing.
// Design: docs/subsystems/renderer/progress/m6/18-link.md.

#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/ModuleCommon.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../BF2/RendDX9/RendDX9Base.h"

#include <cstdio>

namespace dice {
namespace hfe {
namespace dx9rend {

// The D3D9 state manager singleton (dword_1023B984): none in this build.
void* g_stateManager = 0;

// The transparency-antialiasing render state and its on and off codes, which the probe writes
// (rendererProbeTransparencyAA leaves them zero in this build) and the defines read.
unsigned int  g_transparencyAAState = 0;
unsigned char g_transparencyAAOn[4]  = { 0, 0, 0, 0 };
unsigned char g_transparencyAAOff[4] = { 0, 0, 0, 0 };

namespace {

// The open push brackets (StateManager +0x1D6C in the D3D9 build).
unsigned int g_pushDepth = 0;

// The listener subobject: no D3D9 state is held, so a device reset loses and restores nothing.
class StateListener : public DeviceLostResetListener
{
public:
    void onDeviceLost() override {}
    void onDeviceReset() override {}
    void onDeviceDestroy() override {}
};

StateListener g_listener;

// Reports a D3D9 draw or clear that reached the state manager, once per method.
void refused(const char* method, bool& logged)
{
    if (logged)
        return;
    logged = true;
    std::fprintf(stderr, "[rend-vk] state manager: %s draws through D3D9, which the Vulkan build does not "
                         "have; refused (logged once)\n", method);
    std::fflush(stderr);
}

} // anonymous namespace

bool createStateManager(void*)
{
    g_pushDepth = 0;
    ::renddx9abi::logf("StateManager: none (the Vulkan renderer has no D3D9 state to mirror)");
    return true;
}

void releaseStateManager()
{
}

void stateManagerPush()
{
    ++g_pushDepth;
}

void stateManagerPop()
{
    if (g_pushDepth)
        --g_pushDepth;
}

bool stateManagerIsFullyRestored()
{
    return g_pushDepth == 0;
}

void stateManagerForceRestore()
{
    g_pushDepth = 0;
}

DeviceLostResetListener* stateManagerDeviceLostListener()
{
    return &g_listener;
}

void stateManagerSetRenderState(unsigned int, unsigned int) {}
void stateManagerSetRenderStatePersistent(unsigned int, unsigned int) {}
void stateManagerSetSamplerState(unsigned int, unsigned int, unsigned int) {}
void stateManagerSetRenderTarget(unsigned int, IDirect3DSurface9*) {}
void stateManagerSetDepthStencilSurface(IDirect3DSurface9*) {}
void stateManagerSetIndices(IDirect3DIndexBuffer9*) {}
void stateManagerSetStreamSource(unsigned int, IDirect3DVertexBuffer9*, unsigned int, unsigned int) {}
void stateManagerSetVertexDeclaration(IDirect3DVertexDeclaration9*) {}

void stateManagerClear(unsigned int, unsigned int, float, unsigned int, unsigned int, const D3DRECT*)
{
    static bool logged = false;
    refused("Clear", logged);
}

void rendererDrawPrimitive(unsigned int primCount, unsigned int, unsigned int)
{
    static bool logged = false;
    if (primCount)
        refused("DrawPrimitive", logged);
}

void rendererDrawIndexedPrimitive(unsigned int primCount, unsigned int, int, unsigned int, unsigned int,
                                  unsigned int)
{
    static bool logged = false;
    if (primCount)
        refused("DrawIndexedPrimitive", logged);
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice
