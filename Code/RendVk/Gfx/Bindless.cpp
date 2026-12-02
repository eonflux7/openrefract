// rend-rewrite: the bindless table (Device.h: descriptor, sampler).
//
// One descriptor set holds every sampled texture, storage buffer and sampler the renderer uses. It
// is created with update-after-bind and partially-bound bindings, so entries are written when a
// resource is created, while earlier frames that bind the set are still in flight, and entries no
// shader reads may stay unwritten. Every pipeline uses one layout: this set and a block of push
// constants, which carry the table indices and transient addresses a draw needs.
//
// Bindings, mirrored in Shaders/bindless.slang:
//   0  Texture2D[]       a texture with one layer
//   1  Texture2DArray[]  a 2D texture with several layers
//   2  TextureCube[]
//   3  Texture3D[]
//   4  SamplerState[]
//   5  ByteAddressBuffer[]
//   6  RWTexture2D[]     one mip of a storage texture (M4.2), written without a declared format
//   7  SamplerComparisonState[]  binding 4's samplers again, index for index (M6.6): a shader
//      samples with a comparison sampler (SamplerDesc::compare) through this one
// The four texture bindings share one index space; the storage binding has its own. Index 0 of
// each binding is a placeholder, and a freed index points back at it before it is reused, so a
// stale index reads defined data.
#include "DeviceImpl.h"

#include <algorithm>

namespace rendvk {
namespace gfx {

namespace {

// Wanted table sizes; each is lowered to what the GPU allows.
constexpr uint32_t kWantedTextures = 16384;  // per texture binding
constexpr uint32_t kWantedBuffers = 8192;
constexpr uint32_t kWantedSamplers = 256;
constexpr uint32_t kWantedStorage = 1024;
// Uniform buffers: the transient blocks' 256-byte steps, 16 blocks of 4 MiB.
constexpr uint32_t kWantedUniforms = 16 * uint32_t(kTransientUniformBytes / kUniformStride) + 1;
// Below these the GPU is refused.
constexpr uint32_t kMinTextures = 1024;
constexpr uint32_t kMinBuffers = 1024;
constexpr uint32_t kMinSamplers = 64;
constexpr uint32_t kMinStorage = 64;

constexpr uint64_t kPlaceholderBufferBytes = 256;

VkFilter vkFilter(Filter f)
{
    return f == Filter::nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

VkSamplerAddressMode vkAddress(AddressMode m)
{
    switch (m)
    {
    case AddressMode::mirror: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case AddressMode::clamp: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case AddressMode::border: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case AddressMode::wrap: break;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

VkBorderColor vkBorder(BorderColour c)
{
    switch (c)
    {
    case BorderColour::opaqueBlack: return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    case BorderColour::opaqueWhite: return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    case BorderColour::transparentBlack: break;
    }
    return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
}

} // namespace

uint32_t textureBinding(const TextureDesc& desc)
{
    switch (desc.type)
    {
    case TextureType::cube: return kBindingTexCube;
    case TextureType::tex3D: return kBindingTex3D;
    case TextureType::tex2D: break;
    }
    return desc.layers > 1 || desc.array ? kBindingTex2DArray : kBindingTex2D;
}

bool Device::Impl::createTable()
{
    VkPhysicalDeviceVulkan12Properties p12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props.pNext = &p12;
    vkGetPhysicalDeviceProperties2(gpu, &props);
    maxAnisotropy = props.properties.limits.maxSamplerAnisotropy;

    tableTextures = std::min({kWantedTextures,
                              p12.maxDescriptorSetUpdateAfterBindSampledImages / kTextureBindings,
                              p12.maxPerStageDescriptorUpdateAfterBindSampledImages / kTextureBindings});
    tableBuffers = std::min({kWantedBuffers, p12.maxDescriptorSetUpdateAfterBindStorageBuffers,
                             p12.maxPerStageDescriptorUpdateAfterBindStorageBuffers});
    // Two sampler bindings of this size (4 and 7) hold the same samplers.
    tableSamplers = std::min({kWantedSamplers, p12.maxDescriptorSetUpdateAfterBindSamplers / 2,
                              p12.maxPerStageDescriptorUpdateAfterBindSamplers / 2,
                              props.properties.limits.maxSamplerAllocationCount});
    tableStorage = std::min({kWantedStorage, p12.maxDescriptorSetUpdateAfterBindStorageImages,
                             p12.maxPerStageDescriptorUpdateAfterBindStorageImages});
    tableUniforms = std::min({kWantedUniforms, p12.maxDescriptorSetUpdateAfterBindUniformBuffers,
                              p12.maxPerStageDescriptorUpdateAfterBindUniformBuffers});
    const uint64_t resources = uint64_t(tableTextures) * kTextureBindings + tableBuffers +
                               2 * uint64_t(tableSamplers) + tableStorage + tableUniforms;
    if (tableTextures < kMinTextures || tableBuffers < kMinBuffers || tableSamplers < kMinSamplers ||
        tableStorage < kMinStorage || resources > p12.maxPerStageUpdateAfterBindResources)
    {
        logf("the GPU's update-after-bind limits are too small for the bindless table (%u textures, %u "
             "buffers, %u samplers, %u storage textures; %u resources per stage)",
             tableTextures, tableBuffers, tableSamplers, tableStorage, p12.maxPerStageUpdateAfterBindResources);
        return false;
    }

    VkDescriptorSetLayoutBinding bindings[kTableBindings] = {};
    VkDescriptorBindingFlags flags[kTableBindings];
    for (uint32_t i = 0; i < kTableBindings; ++i)
    {
        bindings[i].binding = i;
        bindings[i].stageFlags = VK_SHADER_STAGE_ALL;
        flags[i] = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
        if (i < kTextureBindings)
        {
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            bindings[i].descriptorCount = tableTextures;
        }
    }
    bindings[kBindingSamplers].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    bindings[kBindingSamplers].descriptorCount = tableSamplers;
    bindings[kBindingCompareSamplers].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    bindings[kBindingCompareSamplers].descriptorCount = tableSamplers;
    bindings[kBindingBuffers].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[kBindingBuffers].descriptorCount = tableBuffers;
    bindings[kBindingStorage].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    bindings[kBindingStorage].descriptorCount = tableStorage;
    bindings[kBindingUniforms].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[kBindingUniforms].descriptorCount = tableUniforms;

    VkDescriptorSetLayoutBindingFlagsCreateInfo flagInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    flagInfo.bindingCount = kTableBindings;
    flagInfo.pBindingFlags = flags;
    VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layoutInfo.pNext = &flagInfo;
    layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    layoutInfo.bindingCount = kTableBindings;
    layoutInfo.pBindings = bindings;
    if (!check(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &tableLayout), "vkCreateDescriptorSetLayout"))
        return false;

    const VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, tableTextures * kTextureBindings},
        {VK_DESCRIPTOR_TYPE_SAMPLER, 2 * tableSamplers},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, tableBuffers},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, tableStorage},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, tableUniforms},
    };
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 5;
    poolInfo.pPoolSizes = sizes;
    if (!check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &tablePool), "vkCreateDescriptorPool"))
        return false;
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = tablePool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &tableLayout;
    if (!check(vkAllocateDescriptorSets(device, &alloc, &table), "vkAllocateDescriptorSets"))
        return false;
    nameObject(VK_OBJECT_TYPE_DESCRIPTOR_SET, reinterpret_cast<uint64_t>(table), "bindless table");

    VkPushConstantRange push{kPushStages, 0, kPushConstantBytes};
    VkPipelineLayoutCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipelineInfo.setLayoutCount = 1;
    pipelineInfo.pSetLayouts = &tableLayout;
    pipelineInfo.pushConstantRangeCount = 1;
    pipelineInfo.pPushConstantRanges = &push;
    if (!check(vkCreatePipelineLayout(device, &pipelineInfo, nullptr, &pipelineLayout), "vkCreatePipelineLayout"))
        return false;

    // Placeholders: one 1x1 cube-compatible image with six layers gives the 2D, 2D-array and cube
    // views, and a 1x1x1 image the 3D one. They are cleared to opaque black by the first upload
    // batch, as a D3D9 sampler without a texture reads (0, 0, 0, 1).
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_R8G8B8A8_UNORM;
    image.extent = {1, 1, 1};
    image.mipLevels = 1;
    image.arrayLayers = 6;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo gpuMemory{};
    gpuMemory.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (!check(vmaCreateImage(allocator, &image, &gpuMemory, &placeholderImage, &placeholderImageMemory, nullptr),
               "vmaCreateImage (placeholder)"))
        return false;
    VkImageCreateInfo volume = image;
    volume.flags = 0;
    volume.imageType = VK_IMAGE_TYPE_3D;
    volume.arrayLayers = 1;
    if (!check(vmaCreateImage(allocator, &volume, &gpuMemory, &placeholderVolume, &placeholderVolumeMemory, nullptr),
               "vmaCreateImage (placeholder volume)"))
        return false;
    VkImageCreateInfo storage = image;
    storage.flags = 0;
    storage.arrayLayers = 1;
    storage.usage = VK_IMAGE_USAGE_STORAGE_BIT;
    if (!check(vmaCreateImage(allocator, &storage, &gpuMemory, &placeholderStorage, &placeholderStorageMemory, nullptr),
               "vmaCreateImage (placeholder storage)"))
        return false;
    nameObject(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(placeholderImage), "placeholder texture");
    nameObject(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(placeholderVolume), "placeholder volume");
    nameObject(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(placeholderStorage), "placeholder storage");

    const struct
    {
        VkImage image;
        VkImageViewType type;
        uint32_t layers;
    } views[kTextureBindings] = {
        {placeholderImage, VK_IMAGE_VIEW_TYPE_2D, 1},
        {placeholderImage, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 6},
        {placeholderImage, VK_IMAGE_VIEW_TYPE_CUBE, 6},
        {placeholderVolume, VK_IMAGE_VIEW_TYPE_3D, 1},
    };
    for (uint32_t i = 0; i < kTextureBindings; ++i)
    {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = views[i].image;
        view.viewType = views[i].type;
        view.format = image.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, views[i].layers};
        if (!check(vkCreateImageView(device, &view, nullptr, &placeholderViews[i]), "vkCreateImageView (placeholder)"))
            return false;
    }
    {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = placeholderStorage;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = image.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (!check(vkCreateImageView(device, &view, nullptr, &placeholderStorageView),
                   "vkCreateImageView (placeholder storage)"))
            return false;
    }

    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size = kPlaceholderBufferBytes;
    buffer.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (!check(vmaCreateBuffer(allocator, &buffer, &gpuMemory, &placeholderBuffer, &placeholderBufferMemory, nullptr),
               "vmaCreateBuffer (placeholder)"))
        return false;
    nameObject(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(placeholderBuffer), "placeholder buffer");

    VkCommandBuffer cmd = uploadCmd();
    if (!cmd)
        return false;
    VkImageMemoryBarrier2 toClear[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2},
                                        {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2}};
    for (int i = 0; i < 2; ++i)
    {
        toClear[i].srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        toClear[i].dstStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
        toClear[i].dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        toClear[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        toClear[i].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toClear[i].srcQueueFamilyIndex = toClear[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toClear[i].image = i == 0 ? placeholderImage : placeholderVolume;
        toClear[i].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, i == 0 ? 6u : 1u};
    }
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 2;
    dep.pImageMemoryBarriers = toClear;
    vkCmdPipelineBarrier2(cmd, &dep);
    const VkClearColorValue black{{0.0f, 0.0f, 0.0f, 1.0f}};
    for (int i = 0; i < 2; ++i)
        vkCmdClearColorImage(cmd, toClear[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1,
                             &toClear[i].subresourceRange);
    vkCmdFillBuffer(cmd, placeholderBuffer, 0, VK_WHOLE_SIZE, 0);
    VkImageMemoryBarrier2 toRead[2] = {toClear[0], toClear[1]};
    for (int i = 0; i < 2; ++i)
    {
        toRead[i].srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
        toRead[i].srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        toRead[i].dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        toRead[i].dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT;
        toRead[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toRead[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    dep.pImageMemoryBarriers = toRead;
    vkCmdPipelineBarrier2(cmd, &dep);  // the fill is made visible by the batch's closing barrier
    // The storage placeholder is never cleared: nothing samples it, and what is written to it is
    // never read.
    VkImageMemoryBarrier2 toGeneral = toClear[0];
    toGeneral.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    toGeneral.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    toGeneral.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    toGeneral.image = placeholderStorage;
    toGeneral.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &toGeneral;
    vkCmdPipelineBarrier2(cmd, &dep);

    // Index 0 of every binding.
    for (uint32_t i = 0; i < kTextureBindings; ++i)
        removeTexture(0, i);
    removeBuffer(0);
    removeStorage(0);
    if (addSampler(SamplerDesc()) != 0)
        return false;

    logf("bindless table: %u textures in each of %u bindings, %u buffers, %u samplers, %u storage textures",
         tableTextures, kTextureBindings, tableBuffers, tableSamplers, tableStorage);
    return true;
}

void Device::Impl::destroyTable()
{
    for (SamplerEntry& s : samplers)
        vkDestroySampler(device, s.sampler, nullptr);
    samplers.clear();
    for (VkImageView& v : placeholderViews)
    {
        if (v)
            vkDestroyImageView(device, v, nullptr);
        v = VK_NULL_HANDLE;
    }
    if (placeholderImage)
        vmaDestroyImage(allocator, placeholderImage, placeholderImageMemory);
    if (placeholderVolume)
        vmaDestroyImage(allocator, placeholderVolume, placeholderVolumeMemory);
    if (placeholderBuffer)
        vmaDestroyBuffer(allocator, placeholderBuffer, placeholderBufferMemory);
    if (placeholderStorageView)
        vkDestroyImageView(device, placeholderStorageView, nullptr);
    if (placeholderStorage)
        vmaDestroyImage(allocator, placeholderStorage, placeholderStorageMemory);
    placeholderImage = placeholderVolume = placeholderStorage = VK_NULL_HANDLE;
    placeholderStorageView = VK_NULL_HANDLE;
    placeholderBuffer = VK_NULL_HANDLE;
    if (pipelineLayout)
        vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
    if (tablePool)
        vkDestroyDescriptorPool(device, tablePool, nullptr);  // frees the set
    if (tableLayout)
        vkDestroyDescriptorSetLayout(device, tableLayout, nullptr);
    pipelineLayout = VK_NULL_HANDLE;
    tablePool = VK_NULL_HANDLE;
    table = VK_NULL_HANDLE;
    tableLayout = VK_NULL_HANDLE;
}

namespace {

void writeImage(VkDevice device, VkDescriptorSet table, uint32_t binding, uint32_t index, VkImageView view,
                VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
{
    VkDescriptorImageInfo info{VK_NULL_HANDLE, view, layout};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = table;
    write.dstBinding = binding;
    write.dstArrayElement = index;
    write.descriptorCount = 1;
    write.descriptorType = binding == kBindingStorage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &info;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
}

void writeBuffer(VkDevice device, VkDescriptorSet table, uint32_t index, VkBuffer buffer)
{
    VkDescriptorBufferInfo info{buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = table;
    write.dstBinding = kBindingBuffers;
    write.dstArrayElement = index;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &info;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
}

} // namespace

uint32_t Device::Impl::addTexture(VkImageView view, uint32_t binding, VkImageLayout layout)
{
    uint32_t index;
    if (!freeTextureDescriptors.empty())
    {
        index = freeTextureDescriptors.back();
        freeTextureDescriptors.pop_back();
    }
    else if (nextTextureDescriptor < tableTextures)
        index = nextTextureDescriptor++;
    else
    {
        logf("the bindless table's %u texture entries are used up", tableTextures);
        return 0;
    }
    writeImage(device, table, binding, index, view, layout);
    return index;
}

uint32_t Device::Impl::addStorage(VkImageView view)
{
    uint32_t index;
    if (!freeStorageDescriptors.empty())
    {
        index = freeStorageDescriptors.back();
        freeStorageDescriptors.pop_back();
    }
    else if (nextStorageDescriptor < tableStorage)
        index = nextStorageDescriptor++;
    else
    {
        logf("the bindless table's %u storage texture entries are used up", tableStorage);
        return 0;
    }
    writeImage(device, table, kBindingStorage, index, view, VK_IMAGE_LAYOUT_GENERAL);
    return index;
}

uint32_t Device::Impl::addBuffer(VkBuffer buffer)
{
    uint32_t index;
    if (!freeBufferDescriptors.empty())
    {
        index = freeBufferDescriptors.back();
        freeBufferDescriptors.pop_back();
    }
    else if (nextBufferDescriptor < tableBuffers)
        index = nextBufferDescriptor++;
    else
    {
        logf("the bindless table's %u buffer entries are used up", tableBuffers);
        return 0;
    }
    writeBuffer(device, table, index, buffer);
    return index;
}

// Called once the GPU is done with the entry's resource, so no pending work reads it.
void Device::Impl::removeTexture(uint32_t index, uint32_t binding)
{
    if (tearingDown)
        return;
    writeImage(device, table, binding, index, placeholderViews[binding]);
    if (index != 0)
        freeTextureDescriptors.push_back(index);
}

void Device::Impl::removeStorage(uint32_t index)
{
    if (tearingDown)
        return;
    writeImage(device, table, kBindingStorage, index, placeholderStorageView, VK_IMAGE_LAYOUT_GENERAL);
    if (index != 0)
        freeStorageDescriptors.push_back(index);
}

void Device::Impl::removeBuffer(uint32_t index)
{
    if (tearingDown)
        return;
    writeBuffer(device, table, index, placeholderBuffer);
    if (index != 0)
        freeBufferDescriptors.push_back(index);
}

uint32_t Device::Impl::addUniformBlock(VkBuffer buffer, uint64_t size)
{
    const uint64_t covered = std::min(size, kTransientUniformBytes);
    const uint32_t count = static_cast<uint32_t>(covered / kUniformStride);
    if (count == 0 || nextUniform + count > tableUniforms)
    {
        static bool logged = false;
        if (!logged)
            logf("the bindless table has no uniform-buffer entries left for a transient block (%u of %u used)",
                 nextUniform, tableUniforms);
        logged = true;
        return 0;
    }
    const uint32_t first = nextUniform;
    nextUniform += count;
    std::vector<VkDescriptorBufferInfo> infos(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        const uint64_t at = uint64_t(i) * kUniformStride;
        infos[i] = VkDescriptorBufferInfo{buffer, at, std::min<uint64_t>(kUniformRangeBytes, size - at)};
    }
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = table;
    write.dstBinding = kBindingUniforms;
    write.dstArrayElement = first;
    write.descriptorCount = count;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pBufferInfo = infos.data();
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    return first;
}

void Device::Impl::bindTable(VkCommandBuffer cmd, VkPipelineBindPoint point) const
{
    vkCmdBindDescriptorSets(cmd, point, pipelineLayout, 0, 1, &table, 0, nullptr);
}

uint32_t Device::descriptor(Texture texture) const
{
    const TextureRecord* r = impl_->textures.get(texture);
    return r ? r->descriptor : 0;
}

uint32_t Device::descriptor(Texture texture, TextureView view) const
{
    const TextureRecord* r = impl_->textures.get(texture);
    if (!r)
        return 0;
    return view == TextureView::srgb ? r->srgbDescriptor : r->descriptor;
}

uint32_t Device::storageDescriptor(Texture texture, uint32_t mip) const
{
    const TextureRecord* r = impl_->textures.get(texture);
    return r && mip < r->storageDescriptors.size() ? r->storageDescriptors[mip] : 0;
}

uint32_t Device::descriptor(Buffer buffer) const
{
    const BufferRecord* r = impl_->buffers.get(buffer);
    return r ? r->descriptor : 0;
}

uint32_t Device::sampler(const SamplerDesc& desc)
{
    const int index = impl_->addSampler(desc);
    return index < 0 ? 0 : static_cast<uint32_t>(index);
}

int Device::Impl::addSampler(const SamplerDesc& desc)
{
    Impl& d = *this;
    for (size_t i = 0; i < d.samplers.size(); ++i)
        if (d.samplers[i].desc == desc)
            return static_cast<int>(i);
    if (d.samplers.size() >= d.tableSamplers)
    {
        logf("the bindless table's %u samplers are used up; using sampler 0", d.tableSamplers);
        return -1;
    }
    const VkSampler sampler = makeSampler(desc);
    if (!sampler)
        return -1;
    const uint32_t index = static_cast<uint32_t>(d.samplers.size());
    d.samplers.push_back(Impl::SamplerEntry{desc, sampler});
    writeSampler(index, sampler);
    return static_cast<int>(index);
}

VkSampler Device::Impl::makeSampler(const SamplerDesc& desc)
{
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = vkFilter(desc.magFilter);
    info.minFilter = vkFilter(desc.minFilter);
    info.mipmapMode = desc.mipFilter == MipFilter::linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = vkAddress(desc.addressU);
    info.addressModeV = vkAddress(desc.addressV);
    info.addressModeW = vkAddress(desc.addressW);
    info.mipLodBias = desc.mipBias + (desc.detailBias ? detailBias : 0.0f);
    uint8_t wanted = std::max<uint8_t>(desc.maxAnisotropy, 1);
    if (anisotropyCap)
        wanted = std::min(wanted, anisotropyCap);
    const float anisotropy = std::min(static_cast<float>(wanted), maxAnisotropy);
    info.anisotropyEnable = anisotropy > 1.0f ? VK_TRUE : VK_FALSE;
    info.maxAnisotropy = anisotropy;
    info.minLod = desc.minLod;
    // Mip 0 only: the Vulkan equivalent of D3D9's mip filter "none".
    info.maxLod = desc.mipFilter == MipFilter::none ? desc.minLod : VK_LOD_CLAMP_NONE;
    info.borderColor = vkBorder(desc.border);
    if (desc.compare)
    {
        info.compareEnable = VK_TRUE;
        info.compareOp = static_cast<VkCompareOp>(desc.compareOp);  // CompareOp lists Vulkan's order
    }
    VkSampler sampler = VK_NULL_HANDLE;
    if (!check(vkCreateSampler(device, &info, nullptr, &sampler), "vkCreateSampler"))
        return VK_NULL_HANDLE;
    return sampler;
}

void Device::Impl::writeSampler(uint32_t index, VkSampler sampler)
{
    VkDescriptorImageInfo image{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    VkWriteDescriptorSet writes[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        VkWriteDescriptorSet& write = writes[i];
        write = VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = table;
        write.dstBinding = i == 0 ? kBindingSamplers : kBindingCompareSamplers;
        write.dstArrayElement = index;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        write.pImageInfo = &image;
    }
    vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
}

void Device::setDetailBias(float bias)
{
    Impl& d = *impl_;
    if (bias == d.detailBias)
        return;
    // The samplers are replaced in place: once no submitted frame can read the old ones, the table
    // (update-after-bind) takes the new ones for the frame being recorded too.
    waitIdle();
    d.detailBias = bias;
    uint32_t replaced = 0;
    for (size_t i = 0; i < d.samplers.size(); ++i)
    {
        Impl::SamplerEntry& e = d.samplers[i];
        if (!e.desc.detailBias)
            continue;
        const VkSampler sampler = d.makeSampler(e.desc);
        if (!sampler)
            continue;  // logged; the old one stays
        d.writeSampler(static_cast<uint32_t>(i), sampler);
        vkDestroySampler(d.device, e.sampler, nullptr);
        e.sampler = sampler;
        ++replaced;
    }
    logf("detail mip bias %.2f (%u samplers)", bias, replaced);
}

void Device::setAnisotropyCap(uint8_t cap)
{
    Impl& d = *impl_;
    cap = std::min<uint8_t>(cap, 16);
    if (cap == d.anisotropyCap)
        return;
    // Replaced in place as setDetailBias does; only the samplers that ask for anisotropy change.
    waitIdle();
    d.anisotropyCap = cap;
    uint32_t replaced = 0;
    for (size_t i = 0; i < d.samplers.size(); ++i)
    {
        Impl::SamplerEntry& e = d.samplers[i];
        if (e.desc.maxAnisotropy <= 1)
            continue;
        const VkSampler sampler = d.makeSampler(e.desc);
        if (!sampler)
            continue;  // logged; the old one stays
        d.writeSampler(static_cast<uint32_t>(i), sampler);
        vkDestroySampler(d.device, e.sampler, nullptr);
        e.sampler = sampler;
        ++replaced;
    }
    if (cap)
        logf("anisotropy capped at %u (%u samplers)", unsigned(cap), replaced);
    else
        logf("anisotropy uncapped (%u samplers)", replaced);
}

} // namespace gfx
} // namespace rendvk
