// rend-rewrite: the screen (M6.14). Owns the graphics device, its swapchain on the window and the
// depth target that goes with the swapchain image, and drives the frame: begin, clear, present.
// The renderer opens it when it creates its device and closes it when it releases the device.
// Design: docs/subsystems/renderer/progress/m6/14-device.md.
#ifndef RENDVK_SCREEN_SCREEN_H
#define RENDVK_SCREEN_SCREEN_H

#include "../Gfx/Device.h"

#include <cstdint>
#include <vector>

namespace rendvk {

// The graphics device, or null while the screen is closed.
gfx::Device* device();

namespace screen {

struct Desc
{
    void* window = nullptr;   // the client's SDL_Window, created with SDL_WINDOW_VULKAN
    uint32_t width = 0;       // the back buffer's size in pixels; 0 takes the window's
    uint32_t height = 0;
    bool vsync = true;
};

// Creates the device (with its swapchain on the window) and the depth target. Calls
// rendvk_prepare_pipelines, if linked, once the device exists. Returns false, after logging why,
// if the device cannot be made; the screen then stays closed.
bool open(const Desc& desc);

// Calls rendvk_release_device_objects, if linked, then destroys the depth target and the device,
// which logs its validation count. Does nothing while closed.
void close();

// Takes a new back-buffer size and present mode (a display-mode change or a vsync toggle): the
// depth target is remade at the new size, and the swapchain follows the window's size and the new
// mode before its next image. False while closed.
bool reset(const Desc& desc);

// The back buffer's size, as given to open or reset (the window's if 0 was given).
void size(uint32_t& width, uint32_t& height);

// The depth and stencil target of the back buffer's size (the null handle while closed), and its
// format: d24UnormS8 where the GPU has it, d32FloatS8 otherwise.
gfx::Texture depth();
gfx::Format depthFormat();

// Starts the frame, or returns it if it has started: the device's command list. Null while
// closed or on a device error.
gfx::CommandList* begin();

// The pass a frame user keeps open on the command list across its calls, so that consecutive draws
// share one pass (the 2D helper's, M6.15; the D3D9 stand-in's until M6.18). holdPass ends the pass
// held now, if any, and records `end` as the function that ends the caller's newly begun one;
// endPass ends the held pass (anyone who records passes of their own calls it first); a holder
// that ends its pass itself calls releasePass, which forgets it if `end` holds it.
void holdPass(void (*end)());
void endPass();
void releasePass(void (*end)());

// Records a pass on the swapchain image and the depth target that clears what is asked: the
// colour (as given; the swapchain's values are gamma-space), depth to 1 and stencil to 0. Ends the
// held pass first.
void clear(bool colour, const gfx::Colour& value, bool depth, bool stencil);

// Ends the held pass, then ends and presents the frame (gfx::Device::present), labelled for frame
// timing with `label` (null for none). False on a device error.
bool present(const char* label);

// Reads the swapchain image as drawn so far into `rgb`: 3 bytes a pixel (red, green, blue), rows
// tightly packed, waiting for the GPU; ends the held pass first. False when there is no frame or no
// image to read.
bool readBack(std::vector<uint8_t>& rgb, uint32_t& width, uint32_t& height);

// A display mode in pixels and Hz.
struct Mode
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t refresh = 0;
};

// The primary display's current mode (1280x800 at 60 Hz before the video subsystem runs), and its
// fullscreen modes as the display lists them, largest first (the desktop mode alone if it lists
// none).
Mode desktopMode();
std::vector<Mode> modes();

} // namespace screen
} // namespace rendvk

#endif // RENDVK_SCREEN_SCREEN_H
