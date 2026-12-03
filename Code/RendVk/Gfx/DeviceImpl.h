// rend-rewrite: the device's Vulkan state, shared by the graphics layer's own translation units
// (Device.cpp: instance, swapchain, start-up checks; Frame.cpp: frames, passes, the command list;
// Pipelines.cpp: pipelines; Resources.cpp: buffers, textures, uploads). Never included outside
// Code/RendVk/Gfx.
#ifndef RENDVK_GFX_DEVICEIMPL_H
#define RENDVK_GFX_DEVICEIMPL_H

#include "Device.h"

#include <SDL3/SDL.h>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace rendvk {
namespace gfx {

class FrameTimer;
class ShaderPack;

// Logs one "[rend-vk] gfx: ..." line to stderr and flushes it.
void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));

// Logs a failed call and evaluates to false.
bool check(VkResult r, const char* what);

constexpr uint32_t kFramesInFlight = 2;

// Transient memory read as uniform buffers (M6.11, Device::transient): every kUniformStride bytes of
// a block's first kTransientUniformBytes has a uniform-buffer descriptor of its own.
constexpr uint32_t kUniformStride = 256;
constexpr uint64_t kTransientUniformBytes = 4ull << 20;

// The bindless table's bindings (Bindless.cpp, Shaders/bindless.slang). The texture bindings share
// one index space: a texture's index is written into the binding of its view type only.
enum TableBinding : uint32_t
{
    kBindingTex2D = 0,
    kBindingTex2DArray = 1,
    kBindingTexCube = 2,
    kBindingTex3D = 3,
    kBindingSamplers = 4,
    kBindingBuffers = 5,
    kBindingStorage = 6,  // storage textures, one entry per mip (M4.2)
    kBindingCompareSamplers = 7,  // the samplers again, for comparison sampling (M6.6)
    kBindingUniforms = 8,  // the transient blocks as uniform buffers, one entry per 256 bytes (M6.11)
    kTextureBindings = 4,
    kTableBindings = 9,
};

// Every pipeline uses one layout: the table as set 0 and this many bytes of push constants,
// visible to every stage.
constexpr uint32_t kPushConstantBytes = 128;
constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT;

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
    uint32_t descriptor = 0;  // index in the table's buffer binding; 0 if not a storage buffer
};

struct TextureRecord
{
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;  // the whole texture, for sampling; null if not sampled
    // Attachment views, all aspects, one per mip level and layer (index mip * layers + layer), each
    // made by the first pass that draws into it.
    std::vector<VkImageView> attachmentViews;
    VkImageView srgbView = VK_NULL_HANDLE;  // TextureView::srgb; null if the texture has none
    // A storage texture's views and table indices in the storage binding, one per mip level.
    std::vector<VkImageView> storageViews;
    std::vector<uint32_t> storageDescriptors;
    TextureDesc desc;
    uint32_t descriptor = 0;  // index in the table's texture bindings; 0 if not sampled
    uint32_t srgbDescriptor = 0;  // the sRGB view's index, in the same binding; 0 if none
    // The layout of every subresource as of the commands recorded so far. A sampled texture is in
    // its resting layout (restLayout) whenever no pass or copy is using it, so every submission
    // leaves it there; a target that is not sampled stays in the layout of its last use.
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

// Where a sampled texture rests between passes and copies: the shader-read layout, or the general
// layout for a storage texture, which dispatches write and draws sample in the same layout (M4.2),
// or for a depth target the read-only depth layout, in which a pass can test against it while its
// draws sample it (M5.9, DepthAttachment::readOnly).
inline VkImageLayout restLayout(const TextureDesc& desc)
{
    if (has(desc.usage, TextureUsage::storage))
        return VK_IMAGE_LAYOUT_GENERAL;
    const FormatInfo* const fi = formatInfo(desc.format);
    if (fi && fi->depth)
        return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

// The serial of garbage released while a frame is being recorded: that frame's, which is only
// known when it is submitted (Frame.cpp).
constexpr uint64_t kPendingFrameSerial = ~0ull;

// Vulkan objects waiting for the GPU to pass `serial` before they are destroyed.
struct Garbage
{
    uint64_t serial = 0;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    std::vector<VkImageView> attachmentViews;
    VkImageView srgbView = VK_NULL_HANDLE;
    std::vector<VkImageView> storageViews;
    VmaAllocation allocation = VK_NULL_HANDLE;
    // Table entries to point back at the placeholders and free with the object.
    std::vector<uint32_t> storageDescriptors;
    uint32_t textureDescriptor = 0;
    uint32_t srgbDescriptor = 0;  // in textureBinding too
    uint32_t textureBinding = 0;
    uint32_t bufferDescriptor = 0;
    // A freed geometry-pool range (Pool.cpp), returned to its block's free list.
    Buffer poolBlock;
    uint64_t poolOffset = 0;
    uint64_t poolBytes = 0;
};

// One gpu buffer of the geometry pool (Pool.cpp). Ranges are kept by offset; free ranges next to
// each other are merged.
struct PoolBlock
{
    Buffer buffer;
    uint32_t descriptor = 0;
    uint64_t size = 0;
    std::map<uint64_t, uint64_t> free;  // offset -> bytes
    std::map<uint64_t, uint64_t> used;  // allocated ranges: offset -> bytes, rounded up
    uint64_t usedBytes = 0;             // allocated, or freed and not yet returned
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
    // One frame in flight. The slot is reused once the timeline reaches `serial`, the value its
    // last submission signalled.
    struct Frame
    {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        uint64_t serial = 0;

        // Transient memory (Transient.cpp): upload-memory blocks filled front to back while the
        // frame is built, reset when the slot is opened again.
        std::vector<Buffer> transientBlocks;
        size_t transientBlock = 0;   // the block being filled
        uint64_t transientUsed = 0;  // bytes used in that block
        uint64_t transientBytes = 0; // bytes handed out this frame
        // Per block, the uniform-buffer index of its first 256 bytes (addUniformBlock); 0 if none.
        std::vector<uint32_t> transientUniforms;
    };

    SDL_Window* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    PFN_vkSetDebugUtilsObjectNameEXT setObjectName = nullptr;  // null without validation
    // BF2_REND_VK_PIPELINE_STATS: the driver's statistics of every pipeline's stages (registers,
    // instructions) logged as it is made; null otherwise.
    PFN_vkGetPipelineExecutablePropertiesKHR executableProperties = nullptr;
    PFN_vkGetPipelineExecutableStatisticsKHR executableStatistics = nullptr;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    AdapterInfo adapter;  // filled by pickGpu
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
    bool swapchainCopyable = false;  // images can be a copy source
    PresentMode presentMode = PresentMode::vsync;

    // The upload check's resources (M0.6), destroyed once it has passed.
    Buffer checkVertices;
    Texture checkTexture;

    // The shader pack and the modules made from it so far, by name; pipelines (Pipelines.cpp) by
    // handle index - 1, and by their description's key.
    ShaderPack* pack = nullptr;
    std::map<std::string, VkShaderModule> modules;
    std::vector<VkPipeline> pipelines;
    std::vector<uint8_t> pipelineIsCompute;  // by handle index - 1 (M3.9)
    std::unordered_map<std::string, uint32_t> pipelineKeys;

    Frame frames[kFramesInFlight];
    uint32_t frameIndex = 0;
    bool frameOpen = false;  // frames[frameIndex] has been waited for and may be written
    uint64_t presented = 0;
    uint64_t transientPeak = 0;  // most transient bytes one frame used
    FrameTimer* timer = nullptr;  // BF2_REND_VK_TIMING (Timing.h); null while timing is off

    // The frame being recorded (Frame.cpp).
    bool recording = false;              // frames[frameIndex].cmd is open
    uint32_t image = UINT32_MAX;         // the swapchain image acquired for this frame, if any
    VkImageLayout imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool acquireTried = false;           // no second acquire in a frame whose first one failed
    bool acquireWaited = false;          // a submit of this frame (finish) has waited for the acquire
    struct PassState
    {
        bool open = false;
        bool skipped = false;            // open, but nothing is recorded until endPass
        VkExtent2D area{0, 0};
        Texture colour[kMaxColourTargets];
        bool colourIsSwapchain[kMaxColourTargets] = {};
        uint32_t colourCount = 0;
        Texture depth;
        bool stencil = false;            // the depth target has a stencil aspect
        std::string name;
    } pass;
    CommandList commands{*this};
    // Warnings logged once per kind, by text.
    std::vector<std::string> warned;

    // The bindless table (Bindless.cpp): one descriptor set, bound for every draw and dispatch.
    VkDescriptorSetLayout tableLayout = VK_NULL_HANDLE;
    VkDescriptorPool tablePool = VK_NULL_HANDLE;
    VkDescriptorSet table = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    uint32_t tableTextures = 0;  // entries in each texture binding
    uint32_t tableBuffers = 0;
    uint32_t tableUniforms = 0;
    uint32_t nextUniform = 1;  // the next free uniform-buffer index; 0 is never handed out
    uint32_t tableSamplers = 0;
    uint32_t tableStorage = 0;
    uint32_t nextTextureDescriptor = 1;  // index 0 is the placeholder
    uint32_t nextBufferDescriptor = 1;
    uint32_t nextStorageDescriptor = 1;
    std::vector<uint32_t> freeTextureDescriptors;
    std::vector<uint32_t> freeBufferDescriptors;
    std::vector<uint32_t> freeStorageDescriptors;
    struct SamplerEntry
    {
        SamplerDesc desc;
        VkSampler sampler = VK_NULL_HANDLE;
    };
    std::vector<SamplerEntry> samplers;  // index = table index; 0 is SamplerDesc()
    float detailBias = 0.0f;             // Device::setDetailBias
    float maxAnisotropy = 1.0f;          // the GPU's
    uint8_t anisotropyCap = 0;           // Device::setAnisotropyCap; 0 is none
    // What index 0 and freed entries point at: a 1x1 opaque black texture of each view type and a
    // zeroed 256-byte buffer.
    VkImage placeholderImage = VK_NULL_HANDLE;  // 1x1, 6 layers, cube-compatible
    VmaAllocation placeholderImageMemory = VK_NULL_HANDLE;
    VkImage placeholderVolume = VK_NULL_HANDLE;  // 1x1x1
    VmaAllocation placeholderVolumeMemory = VK_NULL_HANDLE;
    VkImage placeholderStorage = VK_NULL_HANDLE;  // 1x1 RGBA8, in the general layout
    VmaAllocation placeholderStorageMemory = VK_NULL_HANDLE;
    VkImageView placeholderStorageView = VK_NULL_HANDLE;
    VkImageView placeholderViews[kTextureBindings] = {};
    VkBuffer placeholderBuffer = VK_NULL_HANDLE;
    VmaAllocation placeholderBufferMemory = VK_NULL_HANDLE;
    bool tearingDown = false;  // set while the device is destroyed: freed entries are not rewritten

    // Resources (Resources.cpp).
    SlotPool<BufferRecord> buffers;
    SlotPool<TextureRecord> textures;
    std::deque<Garbage> garbage;
    VkCommandPool uploadPool = VK_NULL_HANDLE;
    std::vector<UploadBatch> batches;
    int openBatch = -1;                        // index into batches while uploads are being recorded
    // The bytes the open batch's buffer copies wrote since its last copy-to-copy barrier, per
    // buffer: start to end, disjoint. A copy overlapping one of them is ordered after it by a
    // barrier (orderBufferWrite), so uploads to the same bytes land in call order.
    std::unordered_map<VkBuffer, std::map<uint64_t, uint64_t>> batchWrites;
    std::vector<StagingChunk> openStaging;     // filled by the open batch
    std::deque<StagingChunk> retiredStaging;   // submitted, oldest first
    std::vector<StagingChunk> freeStaging;     // default-size chunks ready for reuse
    uint64_t openStagingBytes = 0;
    uint64_t retiredStagingBytes = 0;
    uint64_t uploadedBytes = 0;                // total ever staged, for the log

    // The geometry pool (Pool.cpp).
    std::vector<PoolBlock> poolBlocks;
    uint32_t poolRanges = 0;
    uint64_t poolUsedBytes = 0;
    uint64_t poolPeakBytes = 0;

    // Device.cpp
    bool createInstance(bool validation);
    bool pickGpu();
    bool createDevice();
    bool createFrames();
    bool chooseFormat();
    bool openFrame();     // waits for the current slot's previous submission and resets it
    void discardFrame();  // drops what the open frame allocated; nothing was submitted for it
    bool createCheckResources(Device& owner);
    bool verifyCheckResources(Device& owner);
    bool checkPasses(Device& owner);  // Check.cpp
    bool checkSwizzles(Device& owner);  // Check.cpp
    bool buildSwapchain();
    void destroySwapchain(VkSwapchainKHR keep);
    VkPresentModeKHR choosePresentMode() const;
    void destroy();

    // Frame.cpp
    bool acquire();       // the frame's swapchain image; false if there is none this frame
    void endPass();
    // Ends and submits the frame's command buffer; `present` also signals the image's present
    // semaphore. Returns the serial it signals, 0 on error.
    uint64_t submitFrame(bool present);
    void swapchainTransition(VkImageLayout layout);
    // Records a barrier that moves a texture to `layout`, after everything recorded before it.
    void transition(TextureRecord& t, VkImageLayout layout);
    // The attachment view of one mip level and layer of a target, made on first use; null on error.
    VkImageView attachmentView(TextureRecord& t, uint32_t mip, uint32_t layer);
    // Logs `text` the first time it is passed; false after that.
    bool warnOnce(const std::string& text);

    // Pipelines.cpp
    VkShaderModule module(const char* name);
    void destroyPipelines();

    // Resources.cpp
    bool createResourceState();     // allocator, timeline, upload pool
    void destroyResourceState();    // after waiting for the GPU: every resource, staging, the allocator
    uint64_t completed() const;     // the highest serial the GPU has finished
    bool waitFor(uint64_t serial);
    void collect();                 // destroys garbage and recycles staging the GPU is done with
    // The serial after which nothing recorded or submitted so far can still use a resource. While
    // a frame is recorded that is the frame's own serial, set when it is submitted.
    uint64_t lastUseSerial() const
    {
        if (recording)
            return kPendingFrameSerial;
        return openBatch >= 0 ? submitted + 1 : submitted;
    }
    VkCommandBuffer uploadCmd();    // the open upload batch's command buffer, opened if needed
    bool submitUploads();
    void orderBufferWrite(VkCommandBuffer cmd, VkBuffer buffer, uint64_t offset, uint64_t size);
    // Reserves `size` bytes of staging memory at a 16-byte boundary for the open batch.
    bool stage(uint64_t size, VkBuffer& buffer, uint64_t& offset, uint8_t*& ptr);
    void nameObject(VkObjectType type, uint64_t handle, const char* name);
    // Logs the statistics of `pipeline`'s stages when BF2_REND_VK_PIPELINE_STATS is on.
    void logPipelineStatistics(VkPipeline pipeline, const char* name);
    void releaseGarbage(const Garbage& g);
    // Moves a live buffer to the garbage list without collecting, for callers inside collect().
    void retire(Buffer buffer);

    // Pool.cpp
    PoolBlock* poolBlock(Buffer buffer);
    void returnPoolRange(Buffer block, uint64_t offset, uint64_t bytes);  // from releaseGarbage
    void destroyPool();  // at device destruction: logs ranges still allocated, destroys the blocks
    bool checkPool(Device& owner);  // Check.cpp
    bool checkStorage(Device& owner);  // Check.cpp

    // Bindless.cpp
    bool createTable();     // after createResourceState: the table, its placeholders, the pipeline layout
    void destroyTable();    // before the allocator goes
    // 0 if the table is full. `layout` is the one the texture rests in (restLayout).
    uint32_t addTexture(VkImageView view, uint32_t binding, VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    uint32_t addBuffer(VkBuffer buffer);
    uint32_t addStorage(VkImageView view);  // 0 if the table is full
    void removeTexture(uint32_t index, uint32_t binding);
    void removeBuffer(uint32_t index);
    // Writes uniform-buffer descriptors for the first kTransientUniformBytes of a transient block,
    // one per kUniformStride bytes, each reaching to kUniformRangeBytes or the block's end; returns the first
    // one's index, or 0 when the table has no room left (logged once).
    uint32_t addUniformBlock(VkBuffer buffer, uint64_t size);
    void removeStorage(uint32_t index);
    int addSampler(const SamplerDesc& desc);  // the table index, or -1 after logging why
    VkSampler makeSampler(const SamplerDesc& desc);  // null after logging why
    void writeSampler(uint32_t index, VkSampler sampler);
    void bindTable(VkCommandBuffer cmd, VkPipelineBindPoint point) const;
};

// The texture binding that a texture's view belongs in.
uint32_t textureBinding(const TextureDesc& desc);

// Format mapping (Resources.cpp).
VkFormat vkFormat(Format format);
Format formatFromVk(VkFormat format);  // Format::undefined if the format has no Format
VkImageAspectFlags aspectOf(const FormatInfo& info);

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_DEVICEIMPL_H
