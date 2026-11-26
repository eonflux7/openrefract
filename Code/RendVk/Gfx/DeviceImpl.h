// rend-rewrite: the device's Vulkan state, shared by the graphics layer's own translation units
// (Device.cpp: instance, swapchain, frames; Resources.cpp: buffers, textures, uploads). Never
// included outside Code/RendVk/Gfx.
#ifndef RENDVK_GFX_DEVICEIMPL_H
#define RENDVK_GFX_DEVICEIMPL_H

#include "Device.h"

#include <SDL3/SDL.h>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <deque>
#include <vector>

namespace rendvk {
namespace gfx {

class ShaderPack;

// Logs one "[rend-vk] gfx: ..." line to stderr and flushes it.
void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));

// Logs a failed call and evaluates to false.
bool check(VkResult r, const char* what);

constexpr uint32_t kFramesInFlight = 2;

// Slots addressed by Buffer and Texture handles. A slot's generation changes when it is freed, so
// a handle to a destroyed resource never reaches the slot's next resource.
template <typename T>
class SlotPool
{
public:
    template <typename Handle>
    Handle add(const T& value)
    {
        uint32_t index;
        if (!free_.empty())
        {
            index = free_.back();
            free_.pop_back();
        }
        else
        {
            index = static_cast<uint32_t>(slots_.size());
            slots_.push_back(Slot());
        }
        Slot& s = slots_[index];
        s.value = value;
        s.live = true;
        ++live_;
        Handle h;
        h.index = index;
        h.generation = s.generation;
        return h;
    }

    template <typename Handle>
    T* get(Handle h)
    {
        if (h.index >= slots_.size())
            return nullptr;
        Slot& s = slots_[h.index];
        return s.live && s.generation == h.generation ? &s.value : nullptr;
    }

    template <typename Handle>
    const T* get(Handle h) const
    {
        return const_cast<SlotPool*>(this)->get(h);
    }

    // Frees the slot; `h` must be live.
    template <typename Handle>
    void remove(Handle h)
    {
        Slot& s = slots_[h.index];
        s.live = false;
        s.value = T();
        if (++s.generation == 0)
            s.generation = 1;
        free_.push_back(h.index);
        --live_;
    }

    // Calls f(T&) for every live slot.
    template <typename F>
    void forEachLive(F f)
    {
        for (Slot& s : slots_)
            if (s.live)
                f(s.value);
    }

    uint32_t live() const { return live_; }

private:
    struct Slot
    {
        T value{};
        uint32_t generation = 1;
        bool live = false;
    };
    std::vector<Slot> slots_;
    std::vector<uint32_t> free_;
    uint32_t live_ = 0;
};

struct BufferRecord
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    uint64_t size = 0;
    Memory memory = Memory::gpu;
    void* mapped = nullptr;
    uint64_t address = 0;
};

struct TextureRecord
{
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;  // the whole texture, for sampling; null if not sampled
    TextureDesc desc;
};

// Vulkan objects waiting for the GPU to pass `serial` before they are destroyed.
struct Garbage
{
    uint64_t serial = 0;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
};

// Host-visible memory that uploads are copied through. Chunks are filled front to back while their
// batch is open, then wait for the batch's serial, then are reused or freed.
struct StagingChunk
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;
    uint64_t size = 0;
    uint64_t used = 0;
    uint64_t serial = 0;
};

// A command buffer that copies staged data; reusable once the GPU has passed `serial`.
struct UploadBatch
{
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    uint64_t serial = 0;
};

struct Device::Impl
{
    struct Frame
    {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence done = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
    };

    SDL_Window* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    PFN_vkSetDebugUtilsObjectNameEXT setObjectName = nullptr;  // null without validation
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VmaAllocator allocator = VK_NULL_HANDLE;

    // Every queue submission signals the next value of this timeline semaphore, so `serial` N is
    // done once the semaphore reaches N. Resource destruction and staging reuse wait on it.
    VkSemaphore timeline = VK_NULL_HANDLE;
    uint64_t submitted = 0;

    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{0, 0};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkSemaphore> rendered;  // one per swapchain image: signalled by the submit, waited by present
    bool rebuild = true;
    PresentMode presentMode = PresentMode::vsync;

    // The check pipeline (M0.5): Shaders/triangle.slang. Since M0.6 it reads its vertices from a
    // gpu buffer through a pointer, and a mip-mapped texture is copied into the frame's corner.
    VkPipelineLayout checkLayout = VK_NULL_HANDLE;
    VkPipeline checkPipeline = VK_NULL_HANDLE;
    Buffer checkVertices;
    Texture checkTexture;

    Frame frames[kFramesInFlight];
    uint32_t frameIndex = 0;
    uint64_t presented = 0;

    // Resources (Resources.cpp).
    SlotPool<BufferRecord> buffers;
    SlotPool<TextureRecord> textures;
    std::deque<Garbage> garbage;
    VkCommandPool uploadPool = VK_NULL_HANDLE;
    std::vector<UploadBatch> batches;
    int openBatch = -1;                        // index into batches while uploads are being recorded
    std::vector<StagingChunk> openStaging;     // filled by the open batch
    std::deque<StagingChunk> retiredStaging;   // submitted, oldest first
    std::vector<StagingChunk> freeStaging;     // default-size chunks ready for reuse
    uint64_t openStagingBytes = 0;
    uint64_t retiredStagingBytes = 0;
    uint64_t uploadedBytes = 0;                // total ever staged, for the log

    // Device.cpp
    bool createInstance(bool validation);
    bool pickGpu();
    bool createDevice();
    bool createFrames();
    bool chooseFormat();
    bool createCheckPipeline(const ShaderPack& pack);
    bool createCheckResources(Device& owner);
    bool verifyCheckResources(Device& owner);
    bool buildSwapchain();
    void destroySwapchain(VkSwapchainKHR keep);
    VkPresentModeKHR choosePresentMode() const;
    bool record(Frame& f, uint32_t image, const Colour& colour);
    void destroy();

    // Resources.cpp
    bool createResourceState();     // allocator, timeline, upload pool
    void destroyResourceState();    // after waiting for the GPU: every resource, staging, the allocator
    uint64_t completed() const;     // the highest serial the GPU has finished
    bool waitFor(uint64_t serial);
    void collect();                 // destroys garbage and recycles staging the GPU is done with
    // The serial after which nothing recorded or submitted so far can still use a resource.
    uint64_t lastUseSerial() const { return openBatch >= 0 ? submitted + 1 : submitted; }
    VkCommandBuffer uploadCmd();    // the open upload batch's command buffer, opened if needed
    bool submitUploads();
    // Reserves `size` bytes of staging memory at a 16-byte boundary for the open batch.
    bool stage(uint64_t size, VkBuffer& buffer, uint64_t& offset, uint8_t*& ptr);
    void nameObject(VkObjectType type, uint64_t handle, const char* name);
    void releaseGarbage(const Garbage& g);
};

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_DEVICEIMPL_H
