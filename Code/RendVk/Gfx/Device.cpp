// rend-rewrite: see Device.h. Buffers, textures and uploads are in Resources.cpp.
#include "DeviceImpl.h"

#include "ShaderPack.h"

#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace rendvk {
namespace gfx {

void logf(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    std::fprintf(stderr, "[rend-vk] gfx: ");
    std::vfprintf(stderr, format, args);
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
    va_end(args);
}

namespace {

const char* resultText(VkResult r)
{
    switch (r)
    {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    default: return "VkResult";
    }
}

} // namespace

bool check(VkResult r, const char* what)
{
    if (r == VK_SUCCESS)
        return true;
    logf("%s failed: %s (%d)", what, resultText(r), static_cast<int>(r));
    return false;
}

namespace {

constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";

bool validationWanted()
{
    if (const char* env = std::getenv("BF2_REND_VK_VALIDATION"))
        return env[0] != '0';
    return BF2_REND_VK_VALIDATION_DEFAULT != 0;
}

std::atomic<unsigned> g_validationErrors{0};
std::atomic<unsigned> g_validationWarnings{0};

VKAPI_ATTR VkBool32 VKAPI_CALL onDebugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                              VkDebugUtilsMessageTypeFlagsEXT,
                                              const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
{
    const char* level = "info";
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
    {
        level = "error";
        ++g_validationErrors;
    }
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
    {
        level = "warning";
        ++g_validationWarnings;
    }
    std::fprintf(stderr, "[rend-vk] validation %s: %s\n", level, data && data->pMessage ? data->pMessage : "?");
    std::fflush(stderr);
    return VK_FALSE;
}

bool hasLayer(const char* name)
{
    uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    for (const VkLayerProperties& l : layers)
        if (std::strcmp(l.layerName, name) == 0)
            return true;
    return false;
}

bool hasInstanceExtension(const char* name)
{
    uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, exts.data());
    for (const VkExtensionProperties& e : exts)
        if (std::strcmp(e.extensionName, name) == 0)
            return true;
    return false;
}

// The Vulkan 1.3 features the renderer relies on (README, "Graphics layer"). A GPU without all of
// them is not used.
struct Features
{
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceFeatures2 core{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};

    Features()
    {
        core.pNext = &v12;
        v12.pNext = &v13;
    }
    Features(const Features&) = delete;
    Features& operator=(const Features&) = delete;

    // Sets exactly the required features, for device creation.
    void require()
    {
        core.features.samplerAnisotropy = VK_TRUE;
        v12.timelineSemaphore = VK_TRUE;
        v12.descriptorIndexing = VK_TRUE;
        v12.runtimeDescriptorArray = VK_TRUE;
        v12.descriptorBindingPartiallyBound = VK_TRUE;
        v12.descriptorBindingVariableDescriptorCount = VK_TRUE;
        v12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
        v12.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
        v12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        v12.bufferDeviceAddress = VK_TRUE;
        v13.dynamicRendering = VK_TRUE;
        v13.synchronization2 = VK_TRUE;
    }

    // Names the first required feature that `this` (as queried from a GPU) lacks, or null.
    const char* missing() const
    {
        if (!core.features.samplerAnisotropy) return "samplerAnisotropy";
        if (!v12.timelineSemaphore) return "timelineSemaphore";
        if (!v12.descriptorIndexing) return "descriptorIndexing";
        if (!v12.runtimeDescriptorArray) return "runtimeDescriptorArray";
        if (!v12.descriptorBindingPartiallyBound) return "descriptorBindingPartiallyBound";
        if (!v12.descriptorBindingVariableDescriptorCount) return "descriptorBindingVariableDescriptorCount";
        if (!v12.descriptorBindingSampledImageUpdateAfterBind) return "descriptorBindingSampledImageUpdateAfterBind";
        if (!v12.descriptorBindingStorageBufferUpdateAfterBind) return "descriptorBindingStorageBufferUpdateAfterBind";
        if (!v12.shaderSampledImageArrayNonUniformIndexing) return "shaderSampledImageArrayNonUniformIndexing";
        if (!v12.bufferDeviceAddress) return "bufferDeviceAddress";
        if (!v13.dynamicRendering) return "dynamicRendering";
        if (!v13.synchronization2) return "synchronization2";
        return nullptr;
    }
};

} // namespace

bool Device::Impl::createInstance(bool validation)
{
    Uint32 sdlCount = 0;
    const char* const* sdlExts = SDL_Vulkan_GetInstanceExtensions(&sdlCount);
    if (!sdlExts)
    {
        logf("SDL_Vulkan_GetInstanceExtensions failed: %s", SDL_GetError());
        return false;
    }
    std::vector<const char*> exts(sdlExts, sdlExts + sdlCount);
    std::vector<const char*> layers;

    if (validation)
    {
        if (!hasLayer(kValidationLayer))
        {
            logf("validation requested but %s is not installed; running without it", kValidationLayer);
            validation = false;
        }
        else if (!hasInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
        {
            logf("validation requested but %s is missing; running without it", VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            validation = false;
        }
        else
        {
            layers.push_back(kValidationLayer);
            exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        }
    }

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "OpenBF2";
    app.pEngineName = "OpenBF2 rend-vk";
    app.apiVersion = VK_API_VERSION_1_3;

    VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                            VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                        VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    debug.pfnUserCallback = onDebugMessage;

    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledLayerCount = static_cast<uint32_t>(layers.size());
    info.ppEnabledLayerNames = layers.data();
    info.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    info.ppEnabledExtensionNames = exts.data();
    if (validation)
        info.pNext = &debug;  // also covers vkCreateInstance and vkDestroyInstance
    if (!check(vkCreateInstance(&info, nullptr, &instance), "vkCreateInstance"))
        return false;

    if (validation)
    {
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        if (!create || !check(create(instance, &debug, nullptr, &messenger), "vkCreateDebugUtilsMessengerEXT"))
            return false;
        setObjectName = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(
            vkGetInstanceProcAddr(instance, "vkSetDebugUtilsObjectNameEXT"));
    }
    logf("instance 1.3, validation %s", validation ? "on" : "off");

    if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface))
    {
        logf("SDL_Vulkan_CreateSurface failed: %s", SDL_GetError());
        return false;
    }
    return true;
}

bool Device::Impl::pickGpu()
{
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> gpus(count);
    vkEnumeratePhysicalDevices(instance, &count, gpus.data());

    int bestScore = -1;
    for (VkPhysicalDevice candidate : gpus)
    {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(candidate, &props);
        if (props.apiVersion < VK_API_VERSION_1_3)
        {
            logf("skipping %s: Vulkan %u.%u", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
                 VK_API_VERSION_MINOR(props.apiVersion));
            continue;
        }
        Features features;
        vkGetPhysicalDeviceFeatures2(candidate, &features.core);
        if (const char* missing = features.missing())
        {
            logf("skipping %s: no %s", props.deviceName, missing);
            continue;
        }

        uint32_t extCount = 0;
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> exts(extCount);
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, exts.data());
        const bool swapchainExt = std::any_of(exts.begin(), exts.end(), [](const VkExtensionProperties& e) {
            return std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
        });
        if (!swapchainExt)
        {
            logf("skipping %s: no %s", props.deviceName, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
            continue;
        }

        // One queue family that does graphics and presents to the window.
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
        int family = -1;
        for (uint32_t i = 0; i < familyCount && family < 0; ++i)
        {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &present);
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present)
                family = static_cast<int>(i);
        }
        if (family < 0)
        {
            logf("skipping %s: no queue family that draws and presents to the window", props.deviceName);
            continue;
        }

        int score = 1;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
            score = 3;
        else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
            score = 2;
        if (score > bestScore)
        {
            bestScore = score;
            gpu = candidate;
            queueFamily = static_cast<uint32_t>(family);
        }
    }
    if (!gpu)
    {
        logf("no usable GPU among %u", count);
        return false;
    }
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    logf("GPU %s (Vulkan %u.%u.%u, driver 0x%x), queue family %u", props.deviceName,
         VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
         VK_API_VERSION_PATCH(props.apiVersion), props.driverVersion, queueFamily);
    return true;
}

bool Device::Impl::createDevice()
{
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;

    Features features;
    features.require();
    const char* exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};

    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext = &features.core;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queueInfo;
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = exts;
    if (!check(vkCreateDevice(gpu, &info, nullptr, &device), "vkCreateDevice"))
        return false;
    vkGetDeviceQueue(device, queueFamily, 0, &queue);
    return true;
}

bool Device::Impl::createFrames()
{
    for (Frame& f : frames)
    {
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool.queueFamilyIndex = queueFamily;
        if (!check(vkCreateCommandPool(device, &pool, nullptr, &f.pool), "vkCreateCommandPool"))
            return false;
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = f.pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        if (!check(vkAllocateCommandBuffers(device, &alloc, &f.cmd), "vkAllocateCommandBuffers"))
            return false;
        VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (!check(vkCreateSemaphore(device, &sem, nullptr, &f.acquired), "vkCreateSemaphore"))
            return false;
    }
    return true;
}

// Picks the swapchain format once, before the first swapchain, so that pipelines can be created
// for it even while the window has no area. It does not change when the swapchain is rebuilt.
bool Device::Impl::chooseFormat()
{
    uint32_t count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data());
    if (formats.empty())
    {
        logf("the surface offers no formats");
        return false;
    }
    format = formats[0].format;
    for (const VkSurfaceFormatKHR& f : formats)
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            format = f.format;
            break;
        }
    return true;
}

bool Device::Impl::createCheckPipeline(const ShaderPack& pack)
{
    const ShaderModuleData* data = pack.find("triangle");
    if (!data)
    {
        logf("shader pack %s has no module 'triangle'", pack.path().c_str());
        return false;
    }
    VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    moduleInfo.codeSize = data->wordCount * sizeof(uint32_t);
    moduleInfo.pCode = data->words;
    VkShaderModule module = VK_NULL_HANDLE;
    if (!check(vkCreateShaderModule(device, &moduleInfo, nullptr, &module), "vkCreateShaderModule"))
        return false;

    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = module;
    stages[0].pName = "vsMain";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = module;
    stages[1].pName = "psMain";

    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;
    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;

    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = pipelineLayout;
    const VkResult r = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &checkPipeline);
    vkDestroyShaderModule(device, module, nullptr);
    if (!check(r, "vkCreateGraphicsPipelines"))
        return false;
    logf("shader pack %s (slangc %s, %zu modules); check pipeline created", pack.path().c_str(),
         pack.compiler().c_str(), pack.moduleCount());
    return true;
}

namespace {

// The check's push constants and per-frame constants, as Shaders/triangle.slang declares them.
struct CheckPush
{
    uint64_t frame;         // address of the frame's CheckFrame, in transient memory
    uint32_t vertexBuffer;  // table indices
    uint32_t texture;
    uint32_t sampler;
    uint32_t pad;
};
static_assert(sizeof(CheckPush) <= kPushConstantBytes, "push constants");

struct CheckFrame
{
    float rotation[2];  // cos, sin of the triangle's angle
    float pad[2];
    float tint[4];
};

// The check's vertex buffer: positions and colours of the M0.5 triangle, read by triangle.slang.
struct CheckVertex
{
    float position[4];
    float colour[4];
};
constexpr CheckVertex kCheckVertices[3] = {
    {{0.0f, -0.6f, 0.0f, 1.0f}, {1.0f, 0.2f, 0.2f, 1.0f}},
    {{0.55f, 0.5f, 0.0f, 1.0f}, {0.2f, 1.0f, 0.2f, 1.0f}},
    {{-0.55f, 0.5f, 0.0f, 1.0f}, {0.2f, 0.3f, 1.0f, 1.0f}},
};

// The check texture: 64x64 RGBA8 with four mip levels. Each level is a checkerboard of the same
// eight squares across, in its own colour, so a wrong level or a wrong row pitch shows on screen.
constexpr uint32_t kCheckTextureSize = 64;
constexpr uint32_t kCheckTextureMips = 4;
constexpr uint32_t kCheckBlitSize = 96;  // each level is copied to the frame at this size

std::vector<uint8_t> checkMip(uint32_t mip)
{
    static const uint8_t colours[kCheckTextureMips][3] = {{240, 120, 30}, {40, 200, 80}, {50, 110, 240}, {220, 60, 200}};
    const uint32_t size = kCheckTextureSize >> mip;
    const uint32_t square = size / 8;
    std::vector<uint8_t> texels(size * size * 4);
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x)
        {
            uint8_t* t = &texels[(y * size + x) * 4];
            const bool light = ((x / square) + (y / square)) % 2 == 0;
            for (int c = 0; c < 3; ++c)
                t[c] = light ? 235 : colours[mip][c];
            t[3] = 255;
        }
    return texels;
}

} // namespace

// The check's vertex buffer and texture, filled through staging uploads. Mip 0 is uploaded from
// rows with padding between them, to exercise the row-pitch path.
bool Device::Impl::createCheckResources(Device& owner)
{
    BufferDesc vb;
    vb.size = sizeof(kCheckVertices);
    vb.usage = BufferUsage::storage;
    vb.name = "check vertices";
    checkVertices = owner.createBuffer(vb);
    if (!checkVertices || !owner.upload(checkVertices, 0, kCheckVertices, sizeof(kCheckVertices)))
        return false;

    TextureDesc td;
    td.format = Format::rgba8Unorm;
    td.usage = TextureUsage::sampled | TextureUsage::copySource;
    td.width = td.height = kCheckTextureSize;
    td.mipLevels = kCheckTextureMips;
    td.name = "check texture";
    checkTexture = owner.createTexture(td);
    if (!checkTexture)
        return false;
    // Nearest filtering, so the checkerboard stays sharp on the triangle; not sampler 0.
    SamplerDesc sd;
    sd.magFilter = sd.minFilter = Filter::nearest;
    checkSampler = owner.sampler(sd);
    for (uint32_t mip = 0; mip < kCheckTextureMips; ++mip)
    {
        std::vector<uint8_t> texels = checkMip(mip);
        uint32_t pitch = 0;
        if (mip == 0)
        {
            const uint32_t row = kCheckTextureSize * 4;
            pitch = row + 36;
            std::vector<uint8_t> padded(pitch * kCheckTextureSize, 0xCD);
            for (uint32_t y = 0; y < kCheckTextureSize; ++y)
                std::memcpy(&padded[y * pitch], &texels[y * row], row);
            texels.swap(padded);
        }
        if (!owner.upload(checkTexture, mip, 0, texels.data(), pitch))
            return false;
    }
    return verifyCheckResources(owner);
}

// Copies the check vertices and texture mip 1 back to the CPU and compares them with what was
// uploaded. Runs once at device creation and waits for the GPU.
bool Device::Impl::verifyCheckResources(Device& owner)
{
    const std::vector<uint8_t> mip1 = checkMip(1);
    BufferDesc rb;
    rb.size = sizeof(kCheckVertices) + mip1.size();
    rb.memory = Memory::readback;
    rb.name = "check readback";
    const Buffer readback = owner.createBuffer(rb);
    if (!readback)
        return false;
    bool ok = submitUploads();
    VkCommandBuffer cmd = ok ? uploadCmd() : VK_NULL_HANDLE;
    if (cmd)
    {
        const BufferRecord& from = *buffers.get(checkVertices);
        const BufferRecord& to = *buffers.get(readback);
        const VkImage image = textures.get(checkTexture)->image;
        VkBufferCopy copy{0, 0, sizeof(kCheckVertices)};
        vkCmdCopyBuffer(cmd, from.buffer, to.buffer, 1, &copy);

        VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        b.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 0, 1};
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &b;
        vkCmdPipelineBarrier2(cmd, &dep);
        VkBufferImageCopy region{};
        region.bufferOffset = sizeof(kCheckVertices);
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1};
        region.imageExtent = {kCheckTextureSize / 2, kCheckTextureSize / 2, 1};
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.buffer, 1, &region);
        b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        b.srcAccessMask = VK_ACCESS_2_NONE;
        b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier2(cmd, &dep);
        ok = submitUploads() && waitFor(submitted);
    }
    else
        ok = false;
    if (ok)
    {
        const uint8_t* back = static_cast<const uint8_t*>(owner.mapped(readback));
        if (std::memcmp(back, kCheckVertices, sizeof(kCheckVertices)) != 0)
        {
            logf("upload check: the vertex buffer read back differs from what was uploaded");
            ok = false;
        }
        else if (std::memcmp(back + sizeof(kCheckVertices), mip1.data(), mip1.size()) != 0)
        {
            logf("upload check: texture mip 1 read back differs from what was uploaded");
            ok = false;
        }
        else
            logf("upload check: vertex buffer and texture mip 1 read back intact (%llu bytes staged)",
                 static_cast<unsigned long long>(uploadedBytes));
    }
    owner.destroy(readback);
    return ok;
}

VkPresentModeKHR Device::Impl::choosePresentMode() const
{
    if (presentMode == PresentMode::vsync)
        return VK_PRESENT_MODE_FIFO_KHR;
    uint32_t count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes.data());
    for (VkPresentModeKHR wanted : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR})
        if (std::find(modes.begin(), modes.end(), wanted) != modes.end())
            return wanted;
    return VK_PRESENT_MODE_FIFO_KHR;
}

// Destroys the image views and per-image semaphores, and the swapchain unless it is `keep` (the
// old swapchain handed to vkCreateSwapchainKHR, destroyed by the caller afterwards).
void Device::Impl::destroySwapchain(VkSwapchainKHR keep)
{
    for (VkImageView v : views)
        vkDestroyImageView(device, v, nullptr);
    for (VkSemaphore s : rendered)
        vkDestroySemaphore(device, s, nullptr);
    views.clear();
    rendered.clear();
    images.clear();
    if (swapchain && swapchain != keep)
        vkDestroySwapchainKHR(device, swapchain, nullptr);
    swapchain = VK_NULL_HANDLE;
}

// Builds the swapchain at the window's current size. Leaves no swapchain, and returns true, while
// the window has no area.
bool Device::Impl::buildSwapchain()
{
    vkDeviceWaitIdle(device);

    VkSurfaceCapabilitiesKHR caps;
    if (!check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps),
               "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"))
        return false;

    VkExtent2D size = caps.currentExtent;
    if (size.width == 0xFFFFFFFFu)
    {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        size.width = std::clamp(static_cast<uint32_t>(std::max(w, 0)), caps.minImageExtent.width,
                                caps.maxImageExtent.width);
        size.height = std::clamp(static_cast<uint32_t>(std::max(h, 0)), caps.minImageExtent.height,
                                 caps.maxImageExtent.height);
    }
    if (size.width == 0 || size.height == 0)
    {
        destroySwapchain(VK_NULL_HANDLE);
        extent = size;
        return true;
    }

    uint32_t imageCount = std::max(caps.minImageCount + 1, 3u);
    if (caps.maxImageCount)
        imageCount = std::min(imageCount, caps.maxImageCount);

    const VkPresentModeKHR mode = choosePresentMode();
    VkSwapchainKHR old = swapchain;
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface;
    info.minImageCount = imageCount;
    info.imageFormat = format;
    info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    info.imageExtent = size;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                            : caps.currentTransform;
    info.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                              ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                              : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    info.presentMode = mode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = old;

    VkSwapchainKHR created = VK_NULL_HANDLE;
    const VkResult r = vkCreateSwapchainKHR(device, &info, nullptr, &created);
    destroySwapchain(old);
    if (old)
        vkDestroySwapchainKHR(device, old, nullptr);
    if (!check(r, "vkCreateSwapchainKHR"))
        return false;
    swapchain = created;
    extent = size;

    uint32_t count = 0;
    vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr);
    images.resize(count);
    vkGetSwapchainImagesKHR(device, swapchain, &count, images.data());
    for (VkImage image : images)
    {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView v = VK_NULL_HANDLE;
        if (!check(vkCreateImageView(device, &view, nullptr, &v), "vkCreateImageView"))
            return false;
        views.push_back(v);
        VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore s = VK_NULL_HANDLE;
        if (!check(vkCreateSemaphore(device, &sem, nullptr, &s), "vkCreateSemaphore"))
            return false;
        rendered.push_back(s);
    }

    const char* modeName = mode == VK_PRESENT_MODE_FIFO_KHR      ? "fifo"
                           : mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox"
                                                                 : "immediate";
    logf("swapchain %ux%u, %u images, format %d, present mode %s", size.width, size.height, count,
         static_cast<int>(format), modeName);
    return true;
}

bool Device::Impl::record(Frame& f, uint32_t image, const Colour& colour, uint64_t frameConstants)
{
    vkResetCommandPool(device, f.pool, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!check(vkBeginCommandBuffer(f.cmd, &begin), "vkBeginCommandBuffer"))
        return false;

    // The acquire semaphore is waited at colour-attachment output, so the layout change is ordered
    // after it by making that stage its source.
    VkImageMemoryBarrier2 toAttachment{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    toAttachment.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    toAttachment.srcAccessMask = VK_ACCESS_2_NONE;
    toAttachment.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    toAttachment.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    toAttachment.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toAttachment.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    toAttachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toAttachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toAttachment.image = images[image];
    toAttachment.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &toAttachment;
    vkCmdPipelineBarrier2(f.cmd, &dep);

    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = views[image];
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.clearValue.color = {{colour.r, colour.g, colour.b, colour.a}};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = {{0, 0}, extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    vkCmdBeginRendering(f.cmd, &rendering);
    VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, extent};
    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, checkPipeline);
    bindTable(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS);
    vkCmdSetViewport(f.cmd, 0, 1, &viewport);
    vkCmdSetScissor(f.cmd, 0, 1, &scissor);
    CheckPush push{};
    push.frame = frameConstants;
    push.vertexBuffer = buffers.get(checkVertices)->descriptor;
    push.texture = textures.get(checkTexture)->descriptor;
    push.sampler = checkSampler;
    vkCmdPushConstants(f.cmd, pipelineLayout, kPushStages, 0, sizeof(push), &push);
    vkCmdDraw(f.cmd, 3, 1, 0, 0);
    vkCmdEndRendering(f.cmd);

    // The check texture's mip levels, side by side in the top-left corner, scaled to one size.
    const VkImage texture = textures.get(checkTexture)->image;
    VkImageMemoryBarrier2 toBlit[2] = {toAttachment, toAttachment};
    toBlit[0].srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    toBlit[0].srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    toBlit[0].dstStageMask = VK_PIPELINE_STAGE_2_BLIT_BIT;
    toBlit[0].dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    toBlit[0].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    toBlit[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toBlit[1].srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    toBlit[1].srcAccessMask = VK_ACCESS_2_NONE;
    toBlit[1].dstStageMask = VK_PIPELINE_STAGE_2_BLIT_BIT;
    toBlit[1].dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    toBlit[1].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    toBlit[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toBlit[1].image = texture;
    toBlit[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, kCheckTextureMips, 0, 1};
    dep.imageMemoryBarrierCount = 2;
    dep.pImageMemoryBarriers = toBlit;
    vkCmdPipelineBarrier2(f.cmd, &dep);
    for (uint32_t mip = 0; mip < kCheckTextureMips; ++mip)
    {
        const uint32_t x = 16 + mip * (kCheckBlitSize + 8);
        const uint32_t y = 16;
        if (x + kCheckBlitSize > extent.width || y + kCheckBlitSize > extent.height)
            continue;  // the frame is too small for this square
        const int32_t size = static_cast<int32_t>(kCheckTextureSize >> mip);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
        blit.srcOffsets[1] = {size, size, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[0] = {static_cast<int32_t>(x), static_cast<int32_t>(y), 0};
        blit.dstOffsets[1] = {static_cast<int32_t>(x + kCheckBlitSize), static_cast<int32_t>(y + kCheckBlitSize), 1};
        vkCmdBlitImage(f.cmd, texture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[image],
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
    }

    VkImageMemoryBarrier2 after[2] = {toBlit[0], toBlit[1]};
    after[0].srcStageMask = VK_PIPELINE_STAGE_2_BLIT_BIT;
    after[0].srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    after[0].dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    after[0].dstAccessMask = VK_ACCESS_2_NONE;
    after[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    after[0].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    after[1].srcStageMask = VK_PIPELINE_STAGE_2_BLIT_BIT;
    after[1].srcAccessMask = VK_ACCESS_2_NONE;
    after[1].dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    after[1].dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT;
    after[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    after[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    dep.pImageMemoryBarriers = after;
    vkCmdPipelineBarrier2(f.cmd, &dep);

    return check(vkEndCommandBuffer(f.cmd), "vkEndCommandBuffer");
}

void Device::Impl::destroy()
{
    if (device)
    {
        vkDeviceWaitIdle(device);
        destroySwapchain(VK_NULL_HANDLE);
        if (checkPipeline) vkDestroyPipeline(device, checkPipeline, nullptr);
        checkPipeline = VK_NULL_HANDLE;
        for (Frame& f : frames)
        {
            if (f.acquired) vkDestroySemaphore(device, f.acquired, nullptr);
            if (f.pool) vkDestroyCommandPool(device, f.pool, nullptr);
            f = Frame();
        }
        destroyResourceState();
        vkDestroyDevice(device, nullptr);
        device = VK_NULL_HANDLE;
    }
    if (surface)
    {
        // Not SDL_Vulkan_DestroySurface: it does nothing once SDL's video subsystem is down, and
        // the renderer's deinit can run after that.
        vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
    }
    if (messenger)
    {
        auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroyMessenger)
            destroyMessenger(instance, messenger, nullptr);
        messenger = VK_NULL_HANDLE;
    }
    if (instance)
    {
        vkDestroyInstance(instance, nullptr);
        instance = VK_NULL_HANDLE;
    }
}

std::unique_ptr<Device> Device::create(const DeviceDesc& desc)
{
    if (!desc.window)
    {
        logf("no window to present to");
        return nullptr;
    }
    std::string packPath;
    if (desc.shaderPack)
        packPath = desc.shaderPack;
    else if (const char* env = std::getenv("BF2_REND_VK_SHADER_PACK"))
        packPath = env;
    else if (const char* base = SDL_GetBasePath())
        packPath = std::string(base) + "rendvk/shaders.pak";
    else
    {
        logf("SDL_GetBasePath failed: %s; set BF2_REND_VK_SHADER_PACK", SDL_GetError());
        return nullptr;
    }
    // The pack is only needed until its pipelines exist; modules are not kept.
    std::unique_ptr<ShaderPack> pack = ShaderPack::load(packPath);
    if (!pack)
        return nullptr;

    std::unique_ptr<Impl> impl(new Impl());
    impl->window = static_cast<SDL_Window*>(desc.window);
    impl->presentMode = desc.presentMode;
    if (!impl->createInstance(validationWanted()) || !impl->pickGpu() || !impl->createDevice() ||
        !impl->createResourceState() || !impl->createTable() || !impl->createFrames() || !impl->chooseFormat() ||
        !impl->createCheckPipeline(*pack) || !impl->buildSwapchain())
    {
        impl->destroy();
        return nullptr;
    }
    impl->rebuild = false;
    std::unique_ptr<Device> device(new Device(std::move(impl)));
    if (!device->impl_->createCheckResources(*device))
        return nullptr;  // the destructor logs and cleans up
    return device;
}

Device::Device(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Device::~Device()
{
    destroy(impl_->checkVertices);
    destroy(impl_->checkTexture);
    size_t transientBlocks = 0;
    for (Impl::Frame& f : impl_->frames)
    {
        transientBlocks += f.transientBlocks.size();
        for (Buffer b : f.transientBlocks)
            destroy(b);
        f.transientBlocks.clear();
    }
    impl_->destroy();
    logf("device destroyed after %llu presents; transient memory: %zu blocks, at most %llu bytes in "
         "one frame; validation: %u errors, %u warnings",
         static_cast<unsigned long long>(impl_->presented), transientBlocks,
         static_cast<unsigned long long>(impl_->transientPeak), g_validationErrors.load(),
         g_validationWarnings.load());
}

void Device::setPresentMode(PresentMode mode)
{
    if (impl_->presentMode == mode)
        return;
    impl_->presentMode = mode;
    impl_->rebuild = true;
}

bool Device::present(const Colour& colour)
{
    Impl& d = *impl_;
    // The slot's previous frame must be done before its command pool, acquire semaphore and
    // transient memory are reused.
    if (!d.openFrame())
        return false;
    // Uploads recorded since the last frame go first, so this frame sees them.
    if (!d.submitUploads())
        return false;
    d.collect();
    if (d.rebuild)
    {
        if (!d.buildSwapchain())
            return false;
        d.rebuild = false;
    }
    if (!d.swapchain)
    {
        // Minimised: look again next time. Nothing was submitted, so the slot stays as it is.
        d.discardFrame();
        d.rebuild = true;
        return true;
    }

    Impl::Frame& f = d.frames[d.frameIndex];
    uint32_t image = 0;
    VkResult r = vkAcquireNextImageKHR(d.device, d.swapchain, UINT64_MAX, f.acquired, VK_NULL_HANDLE, &image);
    if (r == VK_ERROR_OUT_OF_DATE_KHR)
    {
        d.discardFrame();
        d.rebuild = true;
        return true;
    }
    if (r == VK_SUBOPTIMAL_KHR)
        d.rebuild = true;  // the acquired image is still usable this frame
    else if (!check(r, "vkAcquireNextImageKHR"))
        return false;

    // The check's per-frame constants: the triangle turns, one degree per frame.
    const TransientAllocation constants = transient(sizeof(CheckFrame));
    if (!constants)
        return false;
    const float angle = static_cast<float>(d.presented % 360) * 0.0174532925f;
    const CheckFrame frame{{std::cos(angle), std::sin(angle)}, {0.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}};
    std::memcpy(constants.data, &frame, sizeof(frame));
    if (!d.record(f, image, colour, constants.address))
        return false;

    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = f.acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    // The present waits on the binary semaphore; the timeline marks the frame's serial.
    const uint64_t serial = d.submitted + 1;
    VkSemaphoreSubmitInfo signal[2] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO},
                                       {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    signal[0].semaphore = d.rendered[image];
    signal[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    signal[1].semaphore = d.timeline;
    signal[1].value = serial;
    signal[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cmd{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmd.commandBuffer = f.cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd;
    submit.signalSemaphoreInfoCount = 2;
    submit.pSignalSemaphoreInfos = signal;
    if (!check(vkQueueSubmit2(d.queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit2"))
        return false;
    d.submitted = serial;
    f.serial = serial;
    d.frameOpen = false;

    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &d.rendered[image];
    present.swapchainCount = 1;
    present.pSwapchains = &d.swapchain;
    present.pImageIndices = &image;
    r = vkQueuePresentKHR(d.queue, &present);
    d.frameIndex = (d.frameIndex + 1) % kFramesInFlight;
    if (r == VK_ERROR_OUT_OF_DATE_KHR)
    {
        d.rebuild = true;
        return true;
    }
    if (r == VK_SUBOPTIMAL_KHR)
        d.rebuild = true;  // presented, but rebuild before the next frame
    else if (!check(r, "vkQueuePresentKHR"))
        return false;
    ++d.presented;
    return true;
}

} // namespace gfx
} // namespace rendvk
