// rend-rewrite: buffers, textures and staging uploads (Device.h, Resources.h).
//
// Uploads are recorded into an open upload batch: a command buffer that copies from host-visible
// staging chunks. The batch is submitted before the next frame (present) or at flushUploads, and
// signals the device's timeline semaphore. Staging chunks and destroyed resources are released once
// the timeline passes the serial of the last submission that can use them.
#include "DeviceImpl.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace rendvk {
namespace gfx {

namespace {

struct FormatEntry
{
    VkFormat vk;
    FormatInfo info;
};

// In the order of Format.
constexpr FormatEntry kFormats[] = {
    {VK_FORMAT_UNDEFINED, {0, 0, 0, false, false}},
    {VK_FORMAT_R8_UNORM, {1, 1, 1, false, false}},
    {VK_FORMAT_R8G8_UNORM, {2, 1, 1, false, false}},
    {VK_FORMAT_R16_UNORM, {2, 1, 1, false, false}},
    {VK_FORMAT_R8G8B8A8_UNORM, {4, 1, 1, false, false}},
    {VK_FORMAT_R8G8B8A8_SRGB, {4, 1, 1, false, false}},
    {VK_FORMAT_B8G8R8A8_UNORM, {4, 1, 1, false, false}},
    {VK_FORMAT_B8G8R8A8_SRGB, {4, 1, 1, false, false}},
    {VK_FORMAT_R5G6B5_UNORM_PACK16, {2, 1, 1, false, false}},
    {VK_FORMAT_A1R5G5B5_UNORM_PACK16, {2, 1, 1, false, false}},
    {VK_FORMAT_B4G4R4A4_UNORM_PACK16, {2, 1, 1, false, false}},
    {VK_FORMAT_A2B10G10R10_UNORM_PACK32, {4, 1, 1, false, false}},
    {VK_FORMAT_R16_SFLOAT, {2, 1, 1, false, false}},
    {VK_FORMAT_R16G16_SFLOAT, {4, 1, 1, false, false}},
    {VK_FORMAT_R16G16B16A16_SFLOAT, {8, 1, 1, false, false}},
    {VK_FORMAT_R32_SFLOAT, {4, 1, 1, false, false}},
    {VK_FORMAT_R32G32_SFLOAT, {8, 1, 1, false, false}},
    {VK_FORMAT_R32G32B32A32_SFLOAT, {16, 1, 1, false, false}},
    {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, {8, 4, 4, false, false}},
    {VK_FORMAT_BC1_RGBA_SRGB_BLOCK, {8, 4, 4, false, false}},
    {VK_FORMAT_BC2_UNORM_BLOCK, {16, 4, 4, false, false}},
    {VK_FORMAT_BC2_SRGB_BLOCK, {16, 4, 4, false, false}},
    {VK_FORMAT_BC3_UNORM_BLOCK, {16, 4, 4, false, false}},
    {VK_FORMAT_BC3_SRGB_BLOCK, {16, 4, 4, false, false}},
    {VK_FORMAT_BC4_UNORM_BLOCK, {8, 4, 4, false, false}},
    {VK_FORMAT_BC5_UNORM_BLOCK, {16, 4, 4, false, false}},
    {VK_FORMAT_D16_UNORM, {2, 1, 1, true, false}},
    {VK_FORMAT_D24_UNORM_S8_UINT, {4, 1, 1, true, true}},
    {VK_FORMAT_D32_SFLOAT, {4, 1, 1, true, false}},
    {VK_FORMAT_D32_SFLOAT_S8_UINT, {8, 1, 1, true, true}},
};
static_assert(sizeof(kFormats) / sizeof(kFormats[0]) == static_cast<size_t>(Format::count),
              "kFormats must list every Format in order");

constexpr uint64_t kStagingChunkBytes = 16ull << 20;
constexpr size_t kFreeStagingChunks = 4;            // default-size chunks kept for reuse
constexpr uint64_t kOpenStagingFlushBytes = 64ull << 20;     // submit the open batch past this
constexpr uint64_t kRetiredStagingWaitBytes = 192ull << 20;  // wait for the GPU past this
constexpr uint64_t kStagingAlignment = 16;  // a multiple of every format's block size and of 4

uint32_t fullMipChain(uint32_t w, uint32_t h, uint32_t d)
{
    uint32_t largest = std::max(w, std::max(h, d));
    uint32_t levels = 1;
    while (largest > 1)
    {
        largest >>= 1;
        ++levels;
    }
    return levels;
}

VkImageMemoryBarrier2 imageBarrier(VkImage image, VkImageSubresourceRange range, VkImageLayout from,
                                   VkImageLayout to)
{
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = range;
    return b;
}

void cmdBarrier(VkCommandBuffer cmd, const VkMemoryBarrier2* memory, const VkImageMemoryBarrier2* image)
{
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    if (memory)
    {
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = memory;
    }
    if (image)
    {
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = image;
    }
    vkCmdPipelineBarrier2(cmd, &dep);
}

} // namespace

VkFormat vkFormat(Format f)
{
    return static_cast<size_t>(f) < static_cast<size_t>(Format::count) ? kFormats[static_cast<size_t>(f)].vk
                                                                       : VK_FORMAT_UNDEFINED;
}

Format formatFromVk(VkFormat format)
{
    for (size_t i = 1; i < static_cast<size_t>(Format::count); ++i)
        if (kFormats[i].vk == format)
            return static_cast<Format>(i);
    return Format::undefined;
}

VkImageAspectFlags aspectOf(const FormatInfo& info)
{
    if (!info.depth)
        return VK_IMAGE_ASPECT_COLOR_BIT;
    return info.stencil ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
}

namespace {

VkComponentSwizzle vkComponent(Component c)
{
    switch (c)
    {
    case Component::identity: return VK_COMPONENT_SWIZZLE_IDENTITY;
    case Component::zero: return VK_COMPONENT_SWIZZLE_ZERO;
    case Component::one: return VK_COMPONENT_SWIZZLE_ONE;
    case Component::r: return VK_COMPONENT_SWIZZLE_R;
    case Component::g: return VK_COMPONENT_SWIZZLE_G;
    case Component::b: return VK_COMPONENT_SWIZZLE_B;
    case Component::a: return VK_COMPONENT_SWIZZLE_A;
    }
    return VK_COMPONENT_SWIZZLE_IDENTITY;
}

// The sRGB form of a colour format (TextureView::srgb): itself for an sRGB format, undefined for a
// format without one.
Format srgbForm(Format f)
{
    switch (f)
    {
    case Format::rgba8Unorm:
    case Format::rgba8Srgb: return Format::rgba8Srgb;
    case Format::bgra8Unorm:
    case Format::bgra8Srgb: return Format::bgra8Srgb;
    case Format::bc1Unorm:
    case Format::bc1Srgb: return Format::bc1Srgb;
    case Format::bc2Unorm:
    case Format::bc2Srgb: return Format::bc2Srgb;
    case Format::bc3Unorm:
    case Format::bc3Srgb: return Format::bc3Srgb;
    default: return Format::undefined;
    }
}

bool isIdentity(const Swizzle& s)
{
    return s.r == Component::identity && s.g == Component::identity && s.b == Component::identity &&
           s.a == Component::identity;
}

VkImageUsageFlags vkUsage(TextureUsage usage)
{
    VkImageUsageFlags flags = 0;
    // Sampled textures can be filled by upload.
    if (has(usage, TextureUsage::sampled)) flags |= VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (has(usage, TextureUsage::colorTarget)) flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (has(usage, TextureUsage::depthTarget)) flags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (has(usage, TextureUsage::storage)) flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (has(usage, TextureUsage::copySource)) flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    return flags;
}

} // namespace

bool Device::supports(Format format, TextureUsage usage) const
{
    if (!formatInfo(format) || usage == TextureUsage::none)
        return false;
    VkImageFormatProperties props;
    return vkGetPhysicalDeviceImageFormatProperties(impl_->gpu, vkFormat(format), VK_IMAGE_TYPE_2D,
                                                    VK_IMAGE_TILING_OPTIMAL, vkUsage(usage), 0,
                                                    &props) == VK_SUCCESS;
}

const FormatInfo* formatInfo(Format format)
{
    if (format == Format::undefined || static_cast<size_t>(format) >= static_cast<size_t>(Format::count))
        return nullptr;
    return &kFormats[static_cast<size_t>(format)].info;
}

bool Device::Impl::createResourceState()
{
    VmaAllocatorCreateInfo info{};
    info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    info.vulkanApiVersion = VK_API_VERSION_1_3;
    info.instance = instance;
    info.physicalDevice = gpu;
    info.device = device;
    if (!check(vmaCreateAllocator(&info, &allocator), "vmaCreateAllocator"))
        return false;

    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = 0;
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    sem.pNext = &type;
    if (!check(vkCreateSemaphore(device, &sem, nullptr, &timeline), "vkCreateSemaphore (timeline)"))
        return false;
    nameObject(VK_OBJECT_TYPE_SEMAPHORE, reinterpret_cast<uint64_t>(timeline), "device timeline");

    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = queueFamily;
    return check(vkCreateCommandPool(device, &pool, nullptr, &uploadPool), "vkCreateCommandPool (uploads)");
}

void Device::Impl::destroyResourceState()
{
    if (!device)
        return;
    // The caller has waited for the device, so nothing is in use.
    tearingDown = true;
    if (openBatch >= 0)
    {
        vkEndCommandBuffer(batches[openBatch].cmd);
        openBatch = -1;
    }
    for (const Garbage& g : garbage)
        releaseGarbage(g);
    garbage.clear();

    const uint32_t liveBuffers = buffers.live();
    const uint32_t liveTextures = textures.live();
    if (liveBuffers || liveTextures)
        logf("%u buffers and %u textures still alive at device destruction; destroying them", liveBuffers,
             liveTextures);
    buffers.forEachLive([this](BufferRecord& b) {
        Garbage g;
        g.buffer = b.buffer;
        g.allocation = b.allocation;
        releaseGarbage(g);
    });
    textures.forEachLive([this](TextureRecord& t) {
        Garbage g;
        g.image = t.image;
        g.view = t.view;
        g.attachmentViews = std::move(t.attachmentViews);
        g.srgbView = t.srgbView;
        g.allocation = t.allocation;
        releaseGarbage(g);
    });
    buffers = SlotPool<BufferRecord>();
    textures = SlotPool<TextureRecord>();
    destroyTable();

    auto freeChunk = [this](const StagingChunk& c) { vmaDestroyBuffer(allocator, c.buffer, c.allocation); };
    std::for_each(openStaging.begin(), openStaging.end(), freeChunk);
    std::for_each(retiredStaging.begin(), retiredStaging.end(), freeChunk);
    std::for_each(freeStaging.begin(), freeStaging.end(), freeChunk);
    openStaging.clear();
    retiredStaging.clear();
    freeStaging.clear();
    openStagingBytes = retiredStagingBytes = 0;

    if (uploadPool)
        vkDestroyCommandPool(device, uploadPool, nullptr);  // frees the batches' command buffers
    uploadPool = VK_NULL_HANDLE;
    batches.clear();
    if (timeline)
        vkDestroySemaphore(device, timeline, nullptr);
    timeline = VK_NULL_HANDLE;
    if (allocator)
        vmaDestroyAllocator(allocator);
    allocator = VK_NULL_HANDLE;
}

void Device::Impl::nameObject(VkObjectType type, uint64_t handle, const char* name)
{
    if (!setObjectName || !name)
        return;
    VkDebugUtilsObjectNameInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = name;
    setObjectName(device, &info);
}

uint64_t Device::Impl::completed() const
{
    uint64_t value = 0;
    if (timeline)
        vkGetSemaphoreCounterValue(device, timeline, &value);
    return value;
}

bool Device::Impl::waitFor(uint64_t serial)
{
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &timeline;
    info.pValues = &serial;
    return check(vkWaitSemaphores(device, &info, UINT64_MAX), "vkWaitSemaphores");
}

void Device::Impl::releaseGarbage(const Garbage& g)
{
    if (g.poolBlock)
        returnPoolRange(g.poolBlock, g.poolOffset, g.poolBytes);
    if (g.textureDescriptor)
        removeTexture(g.textureDescriptor, g.textureBinding);
    if (g.srgbDescriptor)
        removeTexture(g.srgbDescriptor, g.textureBinding);
    if (g.bufferDescriptor)
        removeBuffer(g.bufferDescriptor);
    for (uint32_t index : g.storageDescriptors)
        if (index)
            removeStorage(index);
    for (VkImageView v : g.storageViews)
        vkDestroyImageView(device, v, nullptr);
    if (g.view)
        vkDestroyImageView(device, g.view, nullptr);
    for (VkImageView v : g.attachmentViews)
        if (v)
            vkDestroyImageView(device, v, nullptr);
    if (g.srgbView)
        vkDestroyImageView(device, g.srgbView, nullptr);
    if (g.image)
        vmaDestroyImage(allocator, g.image, g.allocation);
    else if (g.buffer)
        vmaDestroyBuffer(allocator, g.buffer, g.allocation);
}

void Device::Impl::collect()
{
    const uint64_t done = completed();
    while (!garbage.empty() && garbage.front().serial <= done)
    {
        releaseGarbage(garbage.front());
        garbage.pop_front();
    }
    while (!retiredStaging.empty() && retiredStaging.front().serial <= done)
    {
        StagingChunk c = retiredStaging.front();
        retiredStaging.pop_front();
        retiredStagingBytes -= c.size;
        if (c.size == kStagingChunkBytes && freeStaging.size() < kFreeStagingChunks)
        {
            c.used = 0;
            freeStaging.push_back(c);
        }
        else
            vmaDestroyBuffer(allocator, c.buffer, c.allocation);
    }
}

VkCommandBuffer Device::Impl::uploadCmd()
{
    if (openBatch >= 0)
        return batches[openBatch].cmd;

    const uint64_t done = completed();
    for (size_t i = 0; i < batches.size() && openBatch < 0; ++i)
        if (batches[i].serial <= done)
            openBatch = static_cast<int>(i);
    if (openBatch < 0)
    {
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = uploadPool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        UploadBatch batch;
        if (!check(vkAllocateCommandBuffers(device, &alloc, &batch.cmd), "vkAllocateCommandBuffers (uploads)"))
            return VK_NULL_HANDLE;
        batches.push_back(batch);
        openBatch = static_cast<int>(batches.size() - 1);
    }

    VkCommandBuffer cmd = batches[openBatch].cmd;
    batchWrites.clear();
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!check(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer (uploads)"))
    {
        openBatch = -1;
        return VK_NULL_HANDLE;
    }
    // Copies wait for everything submitted earlier: frames in flight may still read what they
    // overwrite.
    VkMemoryBarrier2 before{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    before.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    before.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    cmdBarrier(cmd, &before, nullptr);
    return cmd;
}

// Copies in one batch are unordered: a copy writing bytes an earlier copy of the batch wrote waits for
// the earlier copies first, so the last upload wins. Copies to disjoint bytes need no barrier.
void Device::Impl::orderBufferWrite(VkCommandBuffer cmd, VkBuffer buffer, uint64_t offset, uint64_t size)
{
    const uint64_t end = offset + size;
    std::map<uint64_t, uint64_t>& written = batchWrites[buffer];
    auto next = written.lower_bound(end);  // the first range starting at or after the end
    const bool overlaps = next != written.begin() && std::prev(next)->second > offset;
    if (overlaps)
    {
        VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        cmdBarrier(cmd, &b, nullptr);
        batchWrites.clear();  // the barrier orders every earlier copy of the batch
        batchWrites[buffer].emplace(offset, end);
        return;
    }
    // Merge with a range ending exactly here or starting exactly at the end, to keep the map short.
    uint64_t start = offset;
    uint64_t stop = end;
    if (next != written.end() && next->first == end)
    {
        stop = next->second;
        next = written.erase(next);
    }
    if (next != written.begin() && std::prev(next)->second == offset)
    {
        start = std::prev(next)->first;
        written.erase(std::prev(next));
    }
    written.emplace(start, stop);
}

bool Device::Impl::submitUploads()
{
    if (openBatch < 0)
        return true;
    UploadBatch& batch = batches[openBatch];
    openBatch = -1;

    // Everything later in the queue, and the CPU reading readback buffers, sees the copies and
    // clears.
    VkMemoryBarrier2 after{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    after.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    after.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    after.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
    after.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT;
    cmdBarrier(batch.cmd, &after, nullptr);
    if (!check(vkEndCommandBuffer(batch.cmd), "vkEndCommandBuffer (uploads)"))
        return false;

    const uint64_t serial = submitted + 1;
    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = timeline;
    signal.value = serial;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cmd{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmd.commandBuffer = batch.cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signal;
    if (!check(vkQueueSubmit2(queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit2 (uploads)"))
        return false;
    submitted = serial;
    batch.serial = serial;

    for (StagingChunk& c : openStaging)
    {
        c.serial = serial;
        retiredStaging.push_back(c);
        retiredStagingBytes += c.size;
    }
    openStaging.clear();
    openStagingBytes = 0;
    return true;
}

bool Device::Impl::stage(uint64_t size, VkBuffer& buffer, uint64_t& offset, uint8_t*& ptr)
{
    if (!openStaging.empty())
    {
        StagingChunk& c = openStaging.back();
        const uint64_t at = (c.used + kStagingAlignment - 1) & ~(kStagingAlignment - 1);
        if (at + size <= c.size)
        {
            c.used = at + size;
            buffer = c.buffer;
            offset = at;
            ptr = c.mapped + at;
            return true;
        }
    }

    // A new chunk. Bound the staging memory the GPU has not consumed yet: submit a large open
    // batch, and wait for the oldest submissions while too much is still in flight.
    if (openStagingBytes >= kOpenStagingFlushBytes)
    {
        if (!submitUploads())
            return false;
        if (!uploadCmd())
            return false;
    }
    while (retiredStagingBytes >= kRetiredStagingWaitBytes && !retiredStaging.empty())
    {
        if (!waitFor(retiredStaging.front().serial))
            return false;
        collect();
    }

    StagingChunk c;
    if (size <= kStagingChunkBytes && !freeStaging.empty())
    {
        c = freeStaging.back();
        freeStaging.pop_back();
    }
    else
    {
        c.size = std::max(size, kStagingChunkBytes);
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = c.size;
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO;
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VmaAllocationInfo out{};
        if (!check(vmaCreateBuffer(allocator, &info, &alloc, &c.buffer, &c.allocation, &out),
                   "vmaCreateBuffer (staging)"))
            return false;
        c.mapped = static_cast<uint8_t*>(out.pMappedData);
        nameObject(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(c.buffer), "staging chunk");
    }
    c.used = size;
    openStaging.push_back(c);
    openStagingBytes += c.size;
    buffer = c.buffer;
    offset = 0;
    ptr = c.mapped;
    return true;
}

Buffer Device::createBuffer(const BufferDesc& desc)
{
    Impl& d = *impl_;
    const char* name = desc.name ? desc.name : "(unnamed)";
    if (desc.size == 0)
    {
        logf("createBuffer %s: size 0", name);
        return Buffer();
    }

    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = desc.size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                 VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    if (has(desc.usage, BufferUsage::vertex)) info.usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (has(desc.usage, BufferUsage::index)) info.usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (has(desc.usage, BufferUsage::uniform)) info.usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (has(desc.usage, BufferUsage::storage)) info.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (has(desc.usage, BufferUsage::indirect)) info.usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    switch (desc.memory)
    {
    case Memory::gpu:
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        break;
    case Memory::upload:
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        break;
    case Memory::readback:
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        break;
    }

    BufferRecord r;
    r.size = desc.size;
    r.memory = desc.memory;
    VmaAllocationInfo out{};
    if (!check(vmaCreateBuffer(d.allocator, &info, &alloc, &r.buffer, &r.allocation, &out), "vmaCreateBuffer"))
    {
        logf("createBuffer %s: %llu bytes refused", name, static_cast<unsigned long long>(desc.size));
        return Buffer();
    }
    r.mapped = desc.memory == Memory::gpu ? nullptr : out.pMappedData;
    VkBufferDeviceAddressInfo addr{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    addr.buffer = r.buffer;
    r.address = vkGetBufferDeviceAddress(d.device, &addr);
    d.nameObject(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(r.buffer), desc.name);
    if (has(desc.usage, BufferUsage::storage))
        r.descriptor = d.addBuffer(r.buffer);
    return d.buffers.add<Buffer>(r);
}

void Device::Impl::retire(Buffer buffer)
{
    const BufferRecord* r = buffers.get(buffer);
    Garbage g;
    g.serial = lastUseSerial();
    g.buffer = r->buffer;
    g.allocation = r->allocation;
    g.bufferDescriptor = r->descriptor;
    garbage.push_back(g);
    buffers.remove(buffer);
}

void Device::destroy(Buffer buffer)
{
    Impl& d = *impl_;
    if (!buffer)
        return;
    if (!d.buffers.get(buffer))
    {
        logf("destroy: stale buffer handle %u/%u", buffer.index, buffer.generation);
        return;
    }
    d.retire(buffer);
    d.collect();
}

Texture Device::createTexture(const TextureDesc& desc)
{
    Impl& d = *impl_;
    const char* name = desc.name ? desc.name : "(unnamed)";
    const FormatInfo* fi = formatInfo(desc.format);
    auto refuse = [name](const char* why) {
        logf("createTexture %s: %s", name, why);
        return Texture();
    };
    if (!fi)
        return refuse("no format");
    if (desc.width == 0 || desc.height == 0 || desc.depth == 0 || desc.layers == 0 || desc.mipLevels == 0)
        return refuse("a zero size, layer count or mip count");
    if (desc.type != TextureType::tex3D && desc.depth != 1)
        return refuse("depth above 1 for a texture that is not 3D");
    if (desc.type == TextureType::tex3D && desc.layers != 1)
        return refuse("array layers for a 3D texture");
    if (desc.type == TextureType::cube && (desc.layers != 6 || desc.width != desc.height))
        return refuse("a cube needs 6 layers of square faces");
    if (desc.mipLevels > fullMipChain(desc.width, desc.height, desc.depth))
        return refuse("more mip levels than the full chain");
    if (desc.usage == TextureUsage::none)
        return refuse("no usage");
    if (has(desc.usage, TextureUsage::storage) &&
        (desc.type != TextureType::tex2D || desc.layers != 1 || !has(desc.usage, TextureUsage::sampled)))
        return refuse("a storage texture that is not a sampled 2D texture of one layer");
    if (!isIdentity(desc.swizzle) && (fi->depth || !has(desc.usage, TextureUsage::sampled)))
        return refuse("a swizzle on a texture that is not a sampled colour texture");
    if (fi->depth ? has(desc.usage, TextureUsage::colorTarget) || has(desc.usage, TextureUsage::storage)
                  : has(desc.usage, TextureUsage::depthTarget))
        return refuse("a usage that does not fit the format");

    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = desc.type == TextureType::tex3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.flags = desc.type == TextureType::cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    info.format = vkFormat(desc.format);
    info.extent = {desc.width, desc.height, desc.depth};
    info.mipLevels = desc.mipLevels;
    info.arrayLayers = desc.layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = vkUsage(desc.usage);
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    // A sampled texture of a format with an sRGB form gets a second view in that form
    // (TextureView::srgb). Targets do not unless they ask (TextureDesc::srgbView), so their
    // compression is not limited by it.
    const Format srgb = has(desc.usage, TextureUsage::sampled) &&
                                (!has(desc.usage, TextureUsage::colorTarget) || desc.srgbView) &&
                                !has(desc.usage, TextureUsage::storage)
                            ? srgbForm(desc.format)
                            : Format::undefined;
    const VkFormat viewFormats[2] = {info.format, vkFormat(srgb)};
    VkImageFormatListCreateInfo formatList{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
    if (srgb != Format::undefined && srgb != desc.format)
    {
        info.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        formatList.viewFormatCount = 2;
        formatList.pViewFormats = viewFormats;
        info.pNext = &formatList;
    }

    VkImageFormatProperties props;
    if (vkGetPhysicalDeviceImageFormatProperties(d.gpu, info.format, info.imageType, info.tiling, info.usage,
                                                 info.flags, &props) != VK_SUCCESS)
        return refuse("the GPU does not offer this format with this usage");
    if (desc.width > props.maxExtent.width || desc.height > props.maxExtent.height ||
        desc.depth > props.maxExtent.depth || desc.layers > props.maxArrayLayers ||
        desc.mipLevels > props.maxMipLevels)
        return refuse("larger than the GPU allows for this format");

    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (has(desc.usage, TextureUsage::colorTarget) || has(desc.usage, TextureUsage::depthTarget))
        alloc.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;

    TextureRecord r;
    r.desc = desc;
    r.desc.name = nullptr;  // not owned
    if (!check(vmaCreateImage(d.allocator, &info, &alloc, &r.image, &r.allocation, nullptr), "vmaCreateImage"))
        return refuse("no memory");
    d.nameObject(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(r.image), desc.name);

    const VkImageSubresourceRange all{aspectOf(*fi), 0, desc.mipLevels, 0, desc.layers};
    if (has(desc.usage, TextureUsage::sampled))
    {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = r.image;
        view.viewType = desc.type == TextureType::tex3D ? VK_IMAGE_VIEW_TYPE_3D
                        : desc.type == TextureType::cube ? VK_IMAGE_VIEW_TYPE_CUBE
                        : desc.layers > 1 || desc.array  ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                                         : VK_IMAGE_VIEW_TYPE_2D;
        view.format = info.format;
        view.components = {vkComponent(desc.swizzle.r), vkComponent(desc.swizzle.g), vkComponent(desc.swizzle.b),
                           vkComponent(desc.swizzle.a)};
        view.subresourceRange = all;
        view.subresourceRange.aspectMask = fi->depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        if (!check(vkCreateImageView(d.device, &view, nullptr, &r.view), "vkCreateImageView"))
        {
            vmaDestroyImage(d.allocator, r.image, r.allocation);
            return refuse("no view");
        }
        if (srgb != Format::undefined && srgb != desc.format)
        {
            view.format = vkFormat(srgb);
            if (!check(vkCreateImageView(d.device, &view, nullptr, &r.srgbView), "vkCreateImageView"))
            {
                vkDestroyImageView(d.device, r.view, nullptr);
                vmaDestroyImage(d.allocator, r.image, r.allocation);
                return refuse("no sRGB view");
            }
        }

        // A storage texture gets a view of each mip for the storage binding.
        for (uint32_t mip = 0; has(desc.usage, TextureUsage::storage) && mip < desc.mipLevels; ++mip)
        {
            VkImageViewCreateInfo mipView = view;
            mipView.components = {};
            mipView.subresourceRange.baseMipLevel = mip;
            mipView.subresourceRange.levelCount = 1;
            VkImageView v = VK_NULL_HANDLE;
            if (!check(vkCreateImageView(d.device, &mipView, nullptr, &v), "vkCreateImageView (storage)"))
            {
                for (VkImageView made : r.storageViews)
                    vkDestroyImageView(d.device, made, nullptr);
                vkDestroyImageView(d.device, r.view, nullptr);
                vmaDestroyImage(d.allocator, r.image, r.allocation);
                return refuse("no storage view");
            }
            r.storageViews.push_back(v);
        }

        // A sampled texture rests in its resting layout (restLayout) from the start, so uploads and
        // draws never meet an undefined layout. Passes and copies return it there (Frame.cpp).
        VkCommandBuffer cmd = d.uploadCmd();
        if (!cmd)
        {
            vkDestroyImageView(d.device, r.view, nullptr);
            for (VkImageView made : r.storageViews)
                vkDestroyImageView(d.device, made, nullptr);
            if (r.srgbView)
                vkDestroyImageView(d.device, r.srgbView, nullptr);
            vmaDestroyImage(d.allocator, r.image, r.allocation);
            return refuse("no upload command buffer");
        }
        const VkImageLayout rest = restLayout(desc);
        VkImageMemoryBarrier2 toRead = imageBarrier(r.image, all, VK_IMAGE_LAYOUT_UNDEFINED, rest);
        toRead.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        toRead.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        toRead.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        cmdBarrier(cmd, nullptr, &toRead);
        r.layout = rest;
        r.descriptor = d.addTexture(r.view, textureBinding(desc), rest);
        for (VkImageView v : r.storageViews)
            r.storageDescriptors.push_back(d.addStorage(v));
        if (r.srgbView)
            r.srgbDescriptor = d.addTexture(r.srgbView, textureBinding(desc));
        else if (srgb == desc.format)
            r.srgbDescriptor = r.descriptor;  // made in its sRGB form: one view serves both
    }
    return d.textures.add<Texture>(r);
}

void Device::destroy(Texture texture)
{
    Impl& d = *impl_;
    if (!texture)
        return;
    TextureRecord* r = d.textures.get(texture);
    if (!r)
    {
        logf("destroy: stale texture handle %u/%u", texture.index, texture.generation);
        return;
    }
    Garbage g;
    g.serial = d.lastUseSerial();
    g.image = r->image;
    g.view = r->view;
    g.attachmentViews = std::move(r->attachmentViews);
    g.srgbView = r->srgbView;
    g.storageViews = std::move(r->storageViews);
    g.storageDescriptors = std::move(r->storageDescriptors);
    g.allocation = r->allocation;
    g.textureDescriptor = r->descriptor;
    g.srgbDescriptor = r->srgbDescriptor;
    g.textureBinding = textureBinding(r->desc);
    d.garbage.push_back(g);
    d.textures.remove(texture);
    d.collect();
}

void* Device::mapped(Buffer buffer) const
{
    const BufferRecord* r = impl_->buffers.get(buffer);
    return r ? r->mapped : nullptr;
}

uint64_t Device::address(Buffer buffer) const
{
    const BufferRecord* r = impl_->buffers.get(buffer);
    return r ? r->address : 0;
}

bool Device::upload(Buffer buffer, uint64_t offset, const void* data, uint64_t size)
{
    Impl& d = *impl_;
    const BufferRecord* r = d.buffers.get(buffer);
    if (!r)
    {
        logf("upload: stale buffer handle %u/%u", buffer.index, buffer.generation);
        return false;
    }
    if (r->memory != Memory::gpu)
    {
        logf("upload: buffer %u is host-visible; write it through mapped()", buffer.index);
        return false;
    }
    if (size == 0 || offset > r->size || size > r->size - offset || !data)
    {
        logf("upload: %llu bytes at %llu do not fit buffer %u (%llu bytes)", static_cast<unsigned long long>(size),
             static_cast<unsigned long long>(offset), buffer.index, static_cast<unsigned long long>(r->size));
        return false;
    }
    const VkBuffer target = r->buffer;
    if (!d.uploadCmd())
        return false;
    VkBuffer staging;
    uint64_t stagingOffset;
    uint8_t* ptr;
    if (!d.stage(size, staging, stagingOffset, ptr))
        return false;
    std::memcpy(ptr, data, size);
    VkBufferCopy region{stagingOffset, offset, size};
    VkCommandBuffer cmd = d.uploadCmd();  // stage() may have submitted the batch and opened a new one
    d.orderBufferWrite(cmd, target, offset, size);
    vkCmdCopyBuffer(cmd, staging, target, 1, &region);
    d.uploadedBytes += size;
    return true;
}

bool Device::describe(Texture texture, TextureDesc& out) const
{
    const TextureRecord* r = impl_->textures.get(texture);
    if (!r)
        return false;
    out = r->desc;
    out.name = nullptr;
    return true;
}

bool Device::upload(Texture texture, uint32_t mip, uint32_t layer, const void* data, uint32_t rowPitch)
{
    return uploadRegion(texture, mip, layer, 0, 0, ~0u, ~0u, data, rowPitch);
}

bool Device::uploadRegion(Texture texture, uint32_t mip, uint32_t layer, uint32_t x, uint32_t y,
                          uint32_t width, uint32_t height, const void* data, uint32_t rowPitch)
{
    Impl& d = *impl_;
    const TextureRecord* r = d.textures.get(texture);
    if (!r)
    {
        logf("upload: stale texture handle %u/%u", texture.index, texture.generation);
        return false;
    }
    const TextureDesc& desc = r->desc;
    const FormatInfo& fi = *formatInfo(desc.format);
    if (!has(desc.usage, TextureUsage::sampled) || fi.depth)
    {
        logf("upload: texture %u is not a sampled colour texture", texture.index);
        return false;
    }
    if (mip >= desc.mipLevels || layer >= desc.layers || !data)
    {
        logf("upload: texture %u has no mip %u layer %u", texture.index, mip, layer);
        return false;
    }
    const uint32_t levelW = std::max(desc.width >> mip, 1u);
    const uint32_t levelH = std::max(desc.height >> mip, 1u);
    const bool whole = width == ~0u && height == ~0u && x == 0 && y == 0;
    const uint32_t w = whole ? levelW : width;
    const uint32_t h = whole ? levelH : height;
    // A region lies inside the level, on block boundaries or reaching the level's edge.
    const bool edgeW = x + w == levelW, edgeH = y + h == levelH;
    if (!whole && (desc.type == TextureType::tex3D || !w || !h || x >= levelW || y >= levelH ||
                   w > levelW - x || h > levelH - y || x % fi.blockWidth || y % fi.blockHeight ||
                   (w % fi.blockWidth && !edgeW) || (h % fi.blockHeight && !edgeH)))
    {
        logf("upload: region %u,%u %ux%u is outside texture %u mip %u or off its blocks", x, y, w, h,
             texture.index, mip);
        return false;
    }
    const uint32_t depth = desc.type == TextureType::tex3D ? std::max(desc.depth >> mip, 1u) : 1u;
    const uint32_t blocksWide = (w + fi.blockWidth - 1) / fi.blockWidth;
    const uint32_t blocksHigh = (h + fi.blockHeight - 1) / fi.blockHeight;
    const uint64_t tightRow = static_cast<uint64_t>(blocksWide) * fi.blockBytes;
    const uint64_t pitch = rowPitch ? rowPitch : tightRow;
    if (pitch < tightRow)
    {
        logf("upload: row pitch %u is below %llu for texture %u mip %u", rowPitch,
             static_cast<unsigned long long>(tightRow), texture.index, mip);
        return false;
    }
    const VkImage image = r->image;
    const VkImageLayout rest = restLayout(r->desc);
    const uint64_t rows = static_cast<uint64_t>(blocksHigh) * depth;
    const uint64_t size = tightRow * rows;

    VkCommandBuffer cmd = d.uploadCmd();
    if (!cmd)
        return false;
    VkBuffer staging;
    uint64_t stagingOffset;
    uint8_t* ptr;
    if (!d.stage(size, staging, stagingOffset, ptr))
        return false;
    cmd = d.uploadCmd();  // stage() may have submitted the batch and opened a new one
    const uint8_t* src = static_cast<const uint8_t*>(data);
    if (pitch == tightRow)
        std::memcpy(ptr, src, size);
    else
        for (uint64_t row = 0; row < rows; ++row)
            std::memcpy(ptr + row * tightRow, src + row * pitch, tightRow);

    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, layer, 1};
    // A region keeps the rest of the level: the copy's layout transition must not discard it.
    VkImageMemoryBarrier2 toCopy = imageBarrier(image, range, rest, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    toCopy.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    toCopy.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    toCopy.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    cmdBarrier(cmd, nullptr, &toCopy);

    VkBufferImageCopy region{};
    region.bufferOffset = stagingOffset;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, layer, 1};
    region.imageOffset = {static_cast<int32_t>(x), static_cast<int32_t>(y), 0};
    region.imageExtent = {w, h, depth};
    vkCmdCopyBufferToImage(cmd, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier2 toRead = imageBarrier(image, range, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, rest);
    toRead.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    toRead.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    toRead.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    toRead.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT;
    cmdBarrier(cmd, nullptr, &toRead);
    d.uploadedBytes += size;
    return true;
}

void Device::flushUploads()
{
    impl_->submitUploads();
    impl_->collect();
}

void Device::waitIdle()
{
    Impl& d = *impl_;
    d.submitUploads();
    vkDeviceWaitIdle(d.device);
    d.collect();
}

} // namespace gfx
} // namespace rendvk
