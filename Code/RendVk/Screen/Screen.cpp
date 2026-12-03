// rend-rewrite: see Screen.h.
#include "Screen.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

// Defined by the 2D drawing (Draw2D.cpp) when it is linked: its pipelines are made once the device
// exists, and its device objects released before the device goes.
extern "C" __attribute__((weak)) void rendvk_prepare_pipelines();
extern "C" __attribute__((weak)) void rendvk_release_device_objects();

namespace rendvk {
namespace {

// Owned, deleted only by close(): a process that exits with the screen open (an input script ending
// in a menu) must not destroy the device from a static destructor, after the Vulkan loader and its
// layers have torn down.
gfx::Device* g_device = nullptr;
gfx::Texture g_depth;
gfx::Format g_depthFormat = gfx::Format::undefined;
uint32_t g_width = 0, g_height = 0;
gfx::Buffer g_readback;
uint64_t g_readbackSize = 0;
void (*g_heldPass)() = nullptr;  // ends the pass held open (screen::holdPass)

gfx::PresentMode presentMode(bool vsync)
{
    return vsync ? gfx::PresentMode::vsync : gfx::PresentMode::immediate;
}

// The size asked for, or the window's in pixels for a zero extent.
void takeSize(const screen::Desc& desc)
{
    int w = 0, h = 0;
    if ((!desc.width || !desc.height) && desc.window)
        SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(desc.window), &w, &h);
    g_width = desc.width ? desc.width : static_cast<uint32_t>(std::max(w, 1));
    g_height = desc.height ? desc.height : static_cast<uint32_t>(std::max(h, 1));
}

void makeDepth()
{
    g_device->destroy(g_depth);
    gfx::TextureDesc desc;
    desc.format = g_depthFormat;
    desc.usage = gfx::TextureUsage::depthTarget;
    desc.width = g_width;
    desc.height = g_height;
    desc.name = "screen depth";
    g_depth = g_device->createTexture(desc);  // a failure is logged by the graphics layer
}

} // namespace

gfx::Device* device()
{
    return g_device;
}

namespace screen {

bool open(const Desc& desc)
{
    if (g_device)
        return true;
    gfx::DeviceDesc deviceDesc;
    deviceDesc.window = desc.window;
    deviceDesc.presentMode = presentMode(desc.vsync);
    g_device = gfx::Device::create(deviceDesc).release();
    if (!g_device)
    {
        std::fprintf(stderr, "[rend-vk] screen: no Vulkan device\n");
        std::fflush(stderr);
        return false;
    }
    g_depthFormat = g_device->supports(gfx::Format::d24UnormS8, gfx::TextureUsage::depthTarget)
                        ? gfx::Format::d24UnormS8
                        : gfx::Format::d32FloatS8;
    takeSize(desc);
    makeDepth();
    std::fprintf(stderr, "[rend-vk] screen: opened %ux%u, %s\n", g_width, g_height,
                 desc.vsync ? "vsync" : "no vsync");
    std::fflush(stderr);
    if (rendvk_prepare_pipelines)
        rendvk_prepare_pipelines();
    return true;
}

void close()
{
    if (!g_device)
        return;
    endPass();
    if (rendvk_release_device_objects)
        rendvk_release_device_objects();
    g_device->destroy(g_depth);
    g_device->destroy(g_readback);
    g_depth = gfx::Texture();
    g_readback = gfx::Buffer();
    g_readbackSize = 0;
    delete g_device;
    g_device = nullptr;
}

bool reset(const Desc& desc)
{
    if (!g_device)
        return false;
    g_device->setPresentMode(presentMode(desc.vsync));
    const uint32_t oldWidth = g_width, oldHeight = g_height;
    takeSize(desc);
    if (g_width != oldWidth || g_height != oldHeight || !g_depth)
        makeDepth();
    return true;
}

void size(uint32_t& width, uint32_t& height)
{
    width = g_width;
    height = g_height;
}

gfx::Texture depth()
{
    return g_depth;
}

gfx::Format depthFormat()
{
    return g_depthFormat;
}

gfx::CommandList* begin()
{
    return g_device ? g_device->beginFrame() : nullptr;
}

void holdPass(void (*end)())
{
    if (g_heldPass != end)
        endPass();
    g_heldPass = end;
}

void endPass()
{
    void (*end)() = g_heldPass;
    g_heldPass = nullptr;
    if (end)
        end();
}

void releasePass(void (*end)())
{
    if (g_heldPass == end)
        g_heldPass = nullptr;
}

void clear(bool colour, const gfx::Colour& value, bool depth, bool stencil)
{
    endPass();
    gfx::CommandList* cmd = begin();
    if (!cmd || (!colour && !depth && !stencil))
        return;
    gfx::PassDesc pass;
    pass.name = "screen clear";
    pass.colourCount = 1;
    pass.colour[0].swapchain = true;
    pass.colour[0].load = colour ? gfx::LoadOp::clear : gfx::LoadOp::load;
    pass.colour[0].clear = value;
    if (g_depth)
    {
        pass.depth.texture = g_depth;
        pass.depth.depthLoad = depth ? gfx::LoadOp::clear : gfx::LoadOp::load;
        pass.depth.stencilLoad = stencil ? gfx::LoadOp::clear : gfx::LoadOp::load;
        pass.depth.clearDepth = 1.0f;
        pass.depth.clearStencil = 0;
    }
    if (cmd->beginPass(pass))
        cmd->endPass();
}

bool present(const char* label)
{
    if (!g_device)
        return false;
    endPass();
    g_device->setTimingLabel(label);
    return g_device->present();
}

bool readBack(std::vector<uint8_t>& rgb, uint32_t& width, uint32_t& height)
{
    endPass();
    gfx::CommandList* cmd = begin();
    if (!cmd)
        return false;
    g_device->swapchainExtent(width, height);
    if (!width || !height)
        return false;
    const uint64_t bytes = uint64_t(width) * height * 4;
    if (!g_readback || g_readbackSize < bytes)
    {
        g_device->destroy(g_readback);
        gfx::BufferDesc desc;
        desc.size = bytes;
        desc.memory = gfx::Memory::readback;
        desc.name = "screen readback";
        g_readback = g_device->createBuffer(desc);
        g_readbackSize = g_readback ? bytes : 0;
        if (!g_readback)
            return false;
    }
    if (!cmd->copySwapchainToBuffer(g_readback) || !g_device->finish())
        return false;
    const uint8_t* src = static_cast<const uint8_t*>(g_device->mapped(g_readback));
    // bgra8Unorm holds blue, green, red; rgba8Unorm red, green, blue.
    const bool bgr = g_device->swapchainFormat() != gfx::Format::rgba8Unorm;
    rgb.resize(std::size_t(width) * height * 3);
    uint8_t* dst = rgb.data();
    for (std::size_t i = 0, n = std::size_t(width) * height; i < n; ++i, src += 4, dst += 3)
    {
        dst[0] = bgr ? src[2] : src[0];
        dst[1] = src[1];
        dst[2] = bgr ? src[0] : src[2];
    }
    return true;
}

Mode desktopMode()
{
    Mode mode;
    mode.width = 1280;
    mode.height = 800;
    mode.refresh = 60;
    if (SDL_WasInit(SDL_INIT_VIDEO))
    {
        if (const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay()))
        {
            mode.width = static_cast<uint32_t>(m->w);
            mode.height = static_cast<uint32_t>(m->h);
            mode.refresh = static_cast<uint32_t>(m->refresh_rate + 0.5f);
        }
    }
    return mode;
}

std::vector<Mode> modes()
{
    std::vector<Mode> out;
    if (SDL_WasInit(SDL_INIT_VIDEO))
    {
        int count = 0;
        if (SDL_DisplayMode** list = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &count))
        {
            for (int i = 0; i < count; ++i)
            {
                Mode mode;
                mode.width = static_cast<uint32_t>(list[i]->w);
                mode.height = static_cast<uint32_t>(list[i]->h);
                mode.refresh = static_cast<uint32_t>(list[i]->refresh_rate + 0.5f);
                out.push_back(mode);
            }
            SDL_free(list);
        }
    }
    if (out.empty())
        out.push_back(desktopMode());
    return out;
}

} // namespace screen
} // namespace rendvk
