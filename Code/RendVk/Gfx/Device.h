// rend-rewrite: the graphics layer's device and swapchain.
//
// The layer is plain Vulkan inside and exposes no Vulkan, SDL or D3D types: callers see only this
// header. It is built as its own library (bf2_rendvk_gfx) so that its translation units never
// include D3D headers, and the D3D9-off stand-in, which does, never includes Vulkan headers.
//
// Not thread-safe: one thread creates, presents and destroys the device. Design and progress:
// docs/rend-rewrite/ (M0.4, M0.5).
#ifndef RENDVK_GFX_DEVICE_H
#define RENDVK_GFX_DEVICE_H

#include <cstdint>
#include <memory>

namespace rendvk {
namespace gfx {

enum class PresentMode
{
    vsync,      // waits for vertical blank (FIFO)
    immediate,  // does not wait: mailbox if the surface offers it, else immediate, else FIFO
};

struct Colour
{
    float r, g, b, a;
};

struct DeviceDesc
{
    void* window = nullptr;  // the client's SDL_Window, created with SDL_WINDOW_VULKAN
    PresentMode presentMode = PresentMode::vsync;
    // The shader pack (ShaderPack.h). Null: rendvk/shaders.pak beside the executable, or the
    // path in the environment variable BF2_REND_VK_SHADER_PACK.
    const char* shaderPack = nullptr;
};

class Device
{
public:
    // Creates the instance, picks a Vulkan 1.3 GPU with the features the renderer needs, and
    // creates the device and a swapchain on the window. It then loads the shader pack and creates
    // the check pipeline from it (M0.5), so no pipeline is created at first draw. Validation is on
    // unless the build is a release build; the environment variable BF2_REND_VK_VALIDATION=0 or 1
    // overrides that. Returns null, after logging why, if any step fails.
    static std::unique_ptr<Device> create(const DeviceDesc& desc);

    // Waits for the GPU, destroys everything, and logs how many validation messages were seen.
    // The window must still exist.
    ~Device();

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // A different mode rebuilds the swapchain before the next present.
    void setPresentMode(PresentMode mode);

    // Acquires the next swapchain image, clears it to `colour`, draws the check pipeline's
    // triangle (Shaders/triangle.slang) over it and presents it. The swapchain
    // follows the window's size in pixels; it is rebuilt when the surface reports a change. While
    // the window has no area (minimised) nothing is presented. Returns false only on a device
    // error, which is logged.
    bool present(const Colour& colour);

    struct Impl;

private:
    explicit Device(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_DEVICE_H
