// rend-rewrite: the graphics layer's device and swapchain.
//
// The layer is plain Vulkan inside and exposes no Vulkan, SDL or D3D types: callers see only this
// header. It is built as its own library (bf2_rendvk_gfx) so that its translation units never
// include D3D headers, and the D3D9-off stand-in, which does, never includes Vulkan headers.
//
// Not thread-safe: one thread creates the device, its resources, uploads, presents and destroys
// it. Design and progress: docs/rend-rewrite/ (M0.4 to M0.7, M1.2).
#ifndef RENDVK_GFX_DEVICE_H
#define RENDVK_GFX_DEVICE_H

#include "Commands.h"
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

struct DeviceDesc
{
    void* window = nullptr;  // the client's SDL_Window, created with SDL_WINDOW_VULKAN
    PresentMode presentMode = PresentMode::vsync;
    // The shader pack (ShaderPack.h). Null: rendvk/shaders.pak beside the executable, or the
    // path in the environment variable BF2_REND_VK_SHADER_PACK.
    const char* shaderPack = nullptr;
};

class CommandList;

// The GPU the device runs on (M6.14), as the driver describes it.
struct AdapterInfo
{
    uint32_t vendorId = 0;          // PCI vendor: 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel
    uint32_t deviceId = 0;
    uint32_t driverVersion = 0;     // in the vendor's own encoding
    uint64_t localMemory = 0;       // bytes in the GPU's largest device-local heap
    char name[256] = {};
};

class Device
{
public:
    // Creates the instance, picks a Vulkan 1.3 GPU with the features the renderer needs, and
    // creates the device, its memory allocator and a swapchain on the window. It then loads the
    // shader pack, which stays loaded for createPipeline, and checks the upload path and the pass
    // path once, each by reading results back: an upload round trip (M0.6), two offscreen passes
    // with a stencil mask, an in-pass clear, a scissored blend and a sampled render target (M1.2),
    // textures sampled through swizzles and blitted (M1.3), the geometry pool's allocator and
    // vertex pulling (M2.4), and a storage texture written by a dispatch (M4.2; Gfx/Check.cpp).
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

    // A different mode rebuilds the swapchain before the next image is acquired.
    void setPresentMode(PresentMode mode);

    // Frame timing: when the environment variable BF2_REND_VK_TIMING names a file, each presented
    // frame gets a line there with its CPU frame time, the time the CPU was blocked in the device,
    // and the GPU time of its commands and of each pass by name (Gfx/Timing.h). The label is
    // written with every frame presented from now on, until it changes; null clears it. Does
    // nothing while timing is off.
    void setTimingLabel(const char* label);

    // Adds `ms` of CPU time under `name` to the frame being built; the timing file's line for the
    // frame lists each name as "cpu:<name>=<ms>/<calls>" (M2.7). Does nothing while timing is off.
    void addCpuTime(const char* name, double ms);

    // Whether frame timing is on (BF2_REND_VK_TIMING), for callers whose measurements cost time.
    bool timing() const;

    // The GPU this device runs on.
    const AdapterInfo& adapter() const;

    // Sets a count of the frame being built under `name` (a string literal); the timing file's line
    // for the frame lists it as "n:<name>=<value>" (M3.6). The last value set in a frame is
    // written. Does nothing while timing is off.
    void addCount(const char* name, uint64_t value);

    // Starts the frame being built, or returns it if it has started: the frame's command list,
    // with nothing recorded yet. Returns null only on a device error, which is logged.
    //
    // Up to two frames are in flight. A frame's slot is opened by its first transient allocation
    // or by beginFrame; that first waits for the GPU to finish the frame that last used the slot,
    // two presents earlier.
    CommandList* beginFrame();

    // Ends the frame being built: ends an open pass, submits pending uploads and then the frame,
    // and presents the swapchain image if a pass drew into it. A frame that never drew into the
    // swapchain is still submitted (its offscreen passes and copies run), and the screen keeps
    // the image presented last. Without a started frame only the uploads are submitted. Returns
    // false only on a device error, which is logged.
    //
    // The swapchain follows the window's size in pixels; it is rebuilt when the surface reports a
    // change. While the window has no area (minimised) passes into the swapchain are skipped.
    bool present();

    // Submits the frame recorded so far and waits until the GPU has finished it, for a readback in
    // the middle of a frame (a screenshot, a render target read by the CPU); not for every frame.
    // The frame stays open: recording continues in the same frame, and its swapchain image stays
    // acquired. Without a started frame it waits for all submitted work. Returns false only on a
    // device error, which is logged.
    bool finish();

    // The format of the swapchain's images, for pipelines that draw into it: bgra8Unorm or
    // rgba8Unorm (the menu is drawn in gamma space; README, decisions). Fixed for the device's life.
    Format swapchainFormat() const;

    // The swapchain's size in pixels, as of the last image acquired or the last rebuild. 0x0 while
    // the window has no area.
    void swapchainExtent(uint32_t& width, uint32_t& height) const;

    // Whether the GPU offers 2D textures of `format` with all of `usage`.
    bool supports(Format format, TextureUsage usage) const;

    // Makes a pipeline, or returns the one made earlier from an equal description (the name is not
    // compared). Shader modules come from the shader pack. Returns the null handle, after logging
    // why, if the module or an entry point is missing or Vulkan refuses the pipeline. Logs a line
    // for a pipeline made after the first present, since those can stall a frame.
    Pipeline createPipeline(const PipelineDesc& desc);

    // Makes a compute pipeline, or returns the one made earlier from the same module and entry
    // point, as createPipeline does (M3.9).
    Pipeline createComputePipeline(const ComputePipelineDesc& desc);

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

    // The description a live texture was created with, its name cleared (M5.4). False for a stale
    // or null handle.
    bool describe(Texture texture, TextureDesc& out) const;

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

    // The table index of one view of a sampled texture (TextureView), in the same binding as its
    // plain view. 0 for a stale handle or a view the texture does not have: a texture whose format
    // has no sRGB form has no sRGB view.
    uint32_t descriptor(Texture texture, TextureView view) const;

    // The table index of one mip level of a storage texture (TextureUsage::storage) in the storage
    // binding (RWTexture2D, Shaders/bindless.slang), from creation until it is destroyed (M4.2). 0,
    // a placeholder whose writes are lost, for a stale handle, a texture without storage usage or a
    // mip it does not have.
    uint32_t storageDescriptor(Texture texture, uint32_t mip = 0) const;

    // The table index of a sampler with this description, created on first use and kept for the
    // device's life. Returns 0, the default sampler, after logging why, if the table's samplers
    // are used up.
    uint32_t sampler(const SamplerDesc& desc);

    // The mip bias added to every sampler made with SamplerDesc::detailBias (M6.4), 0 at first. A
    // change waits for the GPU (waitIdle) and replaces those samplers at their table indices, so it is
    // for a setting that changes, not for every frame.
    void setDetailBias(float bias);

    // The most anisotropy any sampler gets, 1 to 16, whatever its SamplerDesc asks for (the texture
    // filtering setting, M6.12); 0, the default, leaves each sampler its own. A change waits for the
    // GPU and replaces the anisotropic samplers at their table indices, as setDetailBias does.
    void setAnisotropyCap(uint8_t cap);

    // Copies `size` bytes into a gpu buffer at `offset` through staging memory. The copy is
    // recorded now and runs before the next frame, or at flushUploads; `data` can be reused at
    // once. Returns false, after logging why, for a stale handle, a range outside the buffer, or a
    // buffer that is not in gpu memory.
    bool upload(Buffer buffer, uint64_t offset, const void* data, uint64_t size);

    // Replaces one mip level of one array layer (cube face) of a sampled texture, all of its depth
    // slices for a tex3D. Rows of blocks are `rowPitch` bytes apart in `data`, 0 meaning tightly
    // packed; slices follow each other. Recorded and run like a buffer upload.
    bool upload(Texture texture, uint32_t mip, uint32_t layer, const void* data, uint32_t rowPitch = 0);

    // Replaces a rectangle of one mip level of one layer of a sampled 2D or cube texture (M6.16):
    // `width` by `height` texels at (x, y), on block boundaries or reaching the level's edge, the
    // rest of the level kept. Rows of blocks are `rowPitch` bytes apart in `data`, 0 meaning
    // tightly packed. Recorded and run like a buffer upload, so it lands before the next frame's
    // commands: a texture drawn and then changed in the same frame shows the change in both draws.
    bool uploadRegion(Texture texture, uint32_t mip, uint32_t layer, uint32_t x, uint32_t y,
                      uint32_t width, uint32_t height, const void* data, uint32_t rowPitch = 0);

    // The geometry pool (M2.4): vertices and indices of loaded geometry, cut from a few 64 MB gpu
    // buffers that are storage buffers in the bindless table and can be bound as index data.
    //
    // allocate reserves `size` bytes at a multiple of `alignment` (a power of two from 16 to 256)
    // and returns the null range, after logging why, for a bad size or alignment, a size over
    // 128 MB (the storage-buffer range every GPU offers), or when memory runs out. The range is
    // not cleared: fill it with upload before the GPU reads it.
    PoolRange allocate(uint64_t size, uint32_t alignment = 16);

    // Gives a range back. Its bytes are reused once the GPU has finished every submission that may
    // read them, as with destroy; the range must not be read or uploaded to after this. A block
    // that becomes empty is kept while it is the pool's only empty one and is destroyed otherwise,
    // so the pool shrinks again when a map's geometry goes. Freeing the null range does nothing; a
    // range that is not allocated (freed twice, or not from allocate) is logged and ignored.
    void free(const PoolRange& range);

    // Copies `size` bytes into a range at `offset` from its start, as upload(Buffer, ...) does.
    // Returns false, after logging why, for a range that is not allocated or bytes outside it.
    bool upload(const PoolRange& range, uint64_t offset, const void* data, uint64_t size);

    PoolStats poolStats() const;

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

// The frame's commands (Device::beginFrame). Valid until the frame's present. Draws go inside a
// pass; copies outside one. A call that does not fit the state (a draw outside a pass, a pass
// inside a pass, a stale handle) is logged once per kind and skipped.
//
// Layouts and barriers are the layer's business: a sampled texture rests in the shader-read
// layout outside passes, so draws can sample any texture that is not an attachment of the open
// pass. Barriers are conservative (whole textures, all earlier commands).
class CommandList
{
public:
    // Starts a pass. Returns false, and skips every draw and clear until endPass, if the pass
    // draws into the swapchain while the window has no area, or after logging why, if the
    // description is invalid. The viewport and scissor start as the whole render area.
    bool beginPass(const PassDesc& desc);
    void endPass();
    bool inPass() const;  // true between beginPass and endPass, also for a skipped pass

    // The open pass's size in pixels; 0x0 outside a pass or in a skipped one.
    void renderArea(uint32_t& width, uint32_t& height) const;

    // Clears attachments of the open pass inside `rects`, clipped to the render area; no rects
    // means the whole render area. Not limited by the viewport or scissor.
    void clear(const ClearValues& values, const Rect* rects = nullptr, uint32_t rectCount = 0);

    void setViewport(const Viewport& viewport);
    void setScissor(const Rect& rect);  // clipped to the render area
    void setPipeline(Pipeline pipeline);  // a graphics pipeline
    void setStencil(uint8_t reference, uint8_t compareMask = 0xFF, uint8_t writeMask = 0xFF);
    void setBlendConstants(const Colour& colour);
    // Up to 128 bytes, visible to every stage; `offset` and `size` are multiples of 4.
    void pushConstants(const void* data, uint32_t size, uint32_t offset = 0);
    void setVertexBuffer(uint32_t binding, Buffer buffer, uint64_t offset = 0);
    void setIndexBuffer(Buffer buffer, uint64_t offset, IndexType type);
    void draw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t firstVertex = 0, uint32_t firstInstance = 0);
    void drawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t firstIndex = 0,
                     int32_t vertexOffset = 0, uint32_t firstInstance = 0);

    // Draws up to `maxDraws` indexed draws whose arguments (DrawIndexedArgs) lie one after another
    // in `args` from `argsOffset`; the number drawn is the 32-bit count at `countOffset` in `count`,
    // capped at `maxDraws`. Both buffers are made with BufferUsage::indirect; the index buffer and
    // pipeline are the ones set. Inside a pass (M3.9).
    void drawIndexedIndirect(Buffer args, uint64_t argsOffset, Buffer count, uint64_t countOffset, uint32_t maxDraws);

    // As drawIndexedIndirect, for draws without indices (DrawArgs); no index buffer is read (M5.2).
    void drawIndirect(Buffer args, uint64_t argsOffset, Buffer count, uint64_t countOffset, uint32_t maxDraws);

    // Runs a compute pipeline over `x` by `y` by `z` workgroups with `pushSize` bytes of push
    // constants (up to 128), outside a pass. Barriers make everything written before it visible
    // to it, and what it writes visible to every later command (draws, indirect arguments, copies,
    // dispatches). With timing on it is timed under `name` like a pass (M3.9).
    void dispatch(Pipeline pipeline, const void* push, uint32_t pushSize, uint32_t x, uint32_t y = 1, uint32_t z = 1,
                  const char* name = nullptr);

    // With timing on, the GPU time of the commands between these two is written under `name` like a
    // pass's. Inside a pass or out of one, not around a pass's beginning or end, and not nested.
    // Does nothing while timing is off (M4.7).
    void beginTiming(const char* name);
    void endTiming();

    // Sets `size` bytes of a buffer from `offset` (both multiples of 4) to the 32-bit `value`,
    // outside a pass, ordered after every earlier command and before every later one. Returns
    // false, after logging why, for a stale handle or a range outside the buffer (M3.9).
    bool fill(Buffer buffer, uint64_t offset, uint64_t size, uint32_t value);

    // Copies `size` bytes between buffers, outside a pass, ordered like fill; a readback
    // destination is visible to the host once the frame is done. Returns false, after logging why,
    // for a stale handle or a range outside either buffer (M3.9).
    bool copy(Buffer src, uint64_t srcOffset, Buffer dst, uint64_t dstOffset, uint64_t size);

    // Copies one mip level of one layer of a texture made with TextureUsage::copySource into a
    // buffer at `offset`, rows tightly packed. Outside a pass only. Returns false, after logging
    // why, for a stale handle or a range outside the buffer.
    bool copyToBuffer(Texture texture, uint32_t mip, uint32_t layer, Buffer buffer, uint64_t offset = 0);

    // Copies a whole mip level of one layer of a sampled texture from a buffer at `offset`, rows of
    // blocks tightly packed, as upload(Texture, ...) takes them but from GPU memory: for texels a
    // compute pass wrote (M4.3). Outside a pass only, ordered after every earlier command and before
    // every later one. Returns false, after logging why, for a stale handle, a texture that is not
    // sampled or has no such mip and layer, a depth format, or a range outside the buffer.
    bool copyToTexture(Buffer buffer, uint64_t offset, Texture texture, uint32_t mip, uint32_t layer);

    // Copies a rectangle of one texture or of the frame's swapchain image into a rectangle of
    // another, scaling with `filter` where the sizes differ (D3D9's StretchRect). The source is a
    // texture made with TextureUsage::copySource, or the swapchain once a pass of this frame has
    // drawn into it; the destination is a sampled texture (sampled textures can be copied into)
    // or the swapchain. Both are colour formats this GPU can blit, and they are different images.
    // Outside a pass only. Returns false, after logging why, if any of that does not hold or a
    // rectangle is empty or reaches outside its image, and without logging if the swapchain is
    // involved while the window has no area.
    bool blit(const BlitRegion& src, const BlitRegion& dst, Filter filter);

    // Copies the frame's swapchain image, as drawn so far, into a buffer at `offset`, rows tightly
    // packed, in Device::swapchainFormat. Outside a pass only. Returns false if no pass of this
    // frame has drawn into the swapchain yet (there is no image to copy), or, after logging why,
    // for a stale buffer or one too small.
    bool copySwapchainToBuffer(Buffer buffer, uint64_t offset = 0);

private:
    friend class Device;
    friend struct Device::Impl;
    explicit CommandList(Device::Impl& impl) : d_(impl) {}
    Device::Impl& d_;
};

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_DEVICE_H
