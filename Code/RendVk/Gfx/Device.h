// rend-rewrite: the graphics layer's device and swapchain.
//
// The layer is plain Vulkan inside and exposes no Vulkan, SDL or D3D types: callers see only this
// header. It is built as its own library (bf2_rendvk_gfx) so that its translation units never
// include D3D headers, and the D3D9-off stand-in, which does, never includes Vulkan headers.
//
// Not thread-safe: one thread creates the device, its resources, uploads, presents and destroys
// it. Design and progress: docs/rend-rewrite/ (M0.4 to M0.7).
#ifndef RENDVK_GFX_DEVICE_H
#define RENDVK_GFX_DEVICE_H

#include "Resources.h"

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
    // creates the device, its memory allocator and a swapchain on the window. It then loads the
    // shader pack and creates the check pipeline and its resources (M0.5, M0.6), so no pipeline is
    // created at first draw, and reads the resources back once to check the upload path.
    // Validation is on unless the build is a release build; the environment variable
    // BF2_REND_VK_VALIDATION=0 or 1 overrides that. Returns null, after logging why, if any step
    // fails.
    static std::unique_ptr<Device> create(const DeviceDesc& desc);

    // Waits for the GPU, destroys everything, and logs how many validation messages were seen and
    // how many buffers and textures were still alive (and are destroyed now). The window must
    // still exist.
    ~Device();

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // A different mode rebuilds the swapchain before the next present.
    void setPresentMode(PresentMode mode);

    // Ends the frame being built. Submits pending uploads, acquires the next swapchain image,
    // clears it to `colour`, draws the check pipeline's triangle (Shaders/triangle.slang) over it,
    // copies the check texture's mip levels into the top-left corner and presents it. The swapchain
    // follows the window's size in pixels; it is rebuilt when the surface reports a change. While
    // the window has no area (minimised) nothing is presented and the frame's transient memory is
    // dropped. Returns false only on a device error, which is logged.
    //
    // Up to two frames are in flight. The next frame starts with the first transient allocation
    // or present after this one; it first waits for the GPU to finish the frame that last used its
    // slot, two presents earlier.
    bool present(const Colour& colour);

    // Reserves `size` bytes that the CPU writes and the GPU reads in the frame being built only:
    // per-draw constants, dynamic vertices and indices. Valid until that frame's present; the GPU
    // reads them during that frame, and the memory is reused two frames later. `alignment` is a
    // power of two up to 256 (256 covers uniform-buffer offsets on every GPU). Returns an empty
    // allocation, after logging why, on a bad size or alignment, or when memory runs out.
    TransientAllocation transient(uint64_t size, uint32_t alignment = 16);

    // Resources. Creation returns the null handle, after logging why, if the description is
    // invalid or memory runs out. Destruction takes effect once the GPU has finished every
    // submission that may use the resource; the handle is stale at once. Destroying the null handle
    // does nothing.
    Buffer createBuffer(const BufferDesc& desc);
    void destroy(Buffer buffer);
    Texture createTexture(const TextureDesc& desc);
    void destroy(Texture texture);

    // The CPU address of an upload or readback buffer, mapped for its whole life. Null for a gpu
    // buffer or a stale handle. The caller must not write memory that a submitted frame still reads.
    void* mapped(Buffer buffer) const;

    // The buffer's GPU address, for shaders that read it through a pointer. 0 for a stale handle.
    uint64_t address(Buffer buffer) const;

    // Bindless table indices (Shaders/bindless.slang). A sampled texture is in the texture binding
    // of its view type (2D, 2D array, cube, 3D), a storage buffer in the buffer binding, both from
    // creation until it is destroyed; the index is then reused once the GPU is done with it.
    // Index 0 of every binding is a placeholder (an opaque black texel, a zeroed buffer), returned
    // for a stale handle or a resource that is not in the table.
    uint32_t descriptor(Texture texture) const;
    uint32_t descriptor(Buffer buffer) const;

    // The table index of a sampler with this description, created on first use and kept for the
    // device's life. Returns 0, the default sampler, after logging why, if the table's samplers
    // are used up.
    uint32_t sampler(const SamplerDesc& desc);

    // Copies `size` bytes into a gpu buffer at `offset` through staging memory. The copy is
    // recorded now and runs before the next frame, or at flushUploads; `data` can be reused at
    // once. Returns false, after logging why, for a stale handle, a range outside the buffer, or a
    // buffer that is not in gpu memory.
    bool upload(Buffer buffer, uint64_t offset, const void* data, uint64_t size);

    // Replaces one mip level of one array layer (cube face) of a sampled texture, all of its depth
    // slices for a tex3D. Rows of blocks are `rowPitch` bytes apart in `data`, 0 meaning tightly
    // packed; slices follow each other. Recorded and run like a buffer upload.
    bool upload(Texture texture, uint32_t mip, uint32_t layer, const void* data, uint32_t rowPitch = 0);

    // Submits the uploads recorded so far without waiting for them. present() does this first.
    void flushUploads();

    // Waits until the GPU has finished all submitted work, then releases destroyed resources and
    // staging memory. For loading and tests, not for every frame.
    void waitIdle();

    struct Impl;

private:
    explicit Device(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_DEVICE_H
