// rend-rewrite: see Device.h. Buffers, textures and uploads are in Resources.cpp.
#include "DeviceImpl.h"
#include "Timing.h"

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

// BF2_REND_VK_VALIDATION=sync: the layer's synchronization validation as well (M5.2), which finds
// missing or wrong barriers; slow, so only on request.
bool syncValidationWanted()
{
    const char* env = std::getenv("BF2_REND_VK_VALIDATION");
    return env && std::strcmp(env, "sync") == 0;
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
    VkPhysicalDeviceVulkan11Features v11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceFeatures2 core{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};

    Features()
    {
        core.pNext = &v11;
        v11.pNext = &v12;
        v12.pNext = &v13;
    }
    Features(const Features&) = delete;
    Features& operator=(const Features&) = delete;

    // Sets exactly the required features, for device creation.
    void require()
    {
        core.features.samplerAnisotropy = VK_TRUE;
        core.features.drawIndirectFirstInstance = VK_TRUE;  // the GPU scene's draw index (M3.9)
        core.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;  // one storage binding (M4.2)
        core.features.dualSrcBlend = VK_TRUE;  // the water's per-channel transmittance (M5.11)
        core.features.independentBlend = VK_TRUE;  // the scene's motion and mask targets (M6.4)
        core.features.depthBiasClamp = VK_TRUE;  // the shadow maps' slope bias (M6.6)
        core.features.shaderClipDistance = VK_TRUE;  // the light atlas's faces keep to their slots (M6.7)
        v11.shaderDrawParameters = VK_TRUE;  // Slang reads SV_VertexID as VertexIndex - BaseVertex
        v12.timelineSemaphore = VK_TRUE;
        v12.descriptorIndexing = VK_TRUE;
        v12.runtimeDescriptorArray = VK_TRUE;
        v12.descriptorBindingPartiallyBound = VK_TRUE;
        v12.descriptorBindingVariableDescriptorCount = VK_TRUE;
        v12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
        v12.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
        v12.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
        v12.descriptorBindingUniformBufferUpdateAfterBind = VK_TRUE;  // the frame constants (M6.11)
        v12.scalarBlockLayout = VK_TRUE;  // uniform buffers in the storage buffers' layout (M6.11)
        v12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        v12.bufferDeviceAddress = VK_TRUE;
        v12.drawIndirectCount = VK_TRUE;
        v13.dynamicRendering = VK_TRUE;
        v13.synchronization2 = VK_TRUE;
        v13.shaderDemoteToHelperInvocation = VK_TRUE;  // Slang lowers discard to demote
    }

    // Names the first required feature that `this` (as queried from a GPU) lacks, or null.
    const char* missing() const
    {
        if (!core.features.samplerAnisotropy) return "samplerAnisotropy";
        if (!core.features.drawIndirectFirstInstance) return "drawIndirectFirstInstance";
        if (!core.features.shaderStorageImageWriteWithoutFormat) return "shaderStorageImageWriteWithoutFormat";
        if (!core.features.dualSrcBlend) return "dualSrcBlend";
        if (!core.features.independentBlend) return "independentBlend";
        if (!core.features.depthBiasClamp) return "depthBiasClamp";
        if (!core.features.shaderClipDistance) return "shaderClipDistance";
        if (!v11.shaderDrawParameters) return "shaderDrawParameters";
        if (!v12.timelineSemaphore) return "timelineSemaphore";
        if (!v12.descriptorIndexing) return "descriptorIndexing";
        if (!v12.runtimeDescriptorArray) return "runtimeDescriptorArray";
        if (!v12.descriptorBindingPartiallyBound) return "descriptorBindingPartiallyBound";
        if (!v12.descriptorBindingVariableDescriptorCount) return "descriptorBindingVariableDescriptorCount";
        if (!v12.descriptorBindingSampledImageUpdateAfterBind) return "descriptorBindingSampledImageUpdateAfterBind";
        if (!v12.descriptorBindingStorageBufferUpdateAfterBind) return "descriptorBindingStorageBufferUpdateAfterBind";
        if (!v12.descriptorBindingStorageImageUpdateAfterBind) return "descriptorBindingStorageImageUpdateAfterBind";
        if (!v12.descriptorBindingUniformBufferUpdateAfterBind) return "descriptorBindingUniformBufferUpdateAfterBind";
        if (!v12.scalarBlockLayout) return "scalarBlockLayout";
        if (!v12.shaderSampledImageArrayNonUniformIndexing) return "shaderSampledImageArrayNonUniformIndexing";
        if (!v12.bufferDeviceAddress) return "bufferDeviceAddress";
        if (!v12.drawIndirectCount) return "drawIndirectCount";
        if (!v13.dynamicRendering) return "dynamicRendering";
        if (!v13.synchronization2) return "synchronization2";
        if (!v13.shaderDemoteToHelperInvocation) return "shaderDemoteToHelperInvocation";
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
    const bool sync = validation && syncValidationWanted();
    const VkValidationFeatureEnableEXT syncFeature = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    VkValidationFeaturesEXT features{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
    features.enabledValidationFeatureCount = 1;
    features.pEnabledValidationFeatures = &syncFeature;
    if (validation)
        info.pNext = &debug;  // also covers vkCreateInstance and vkDestroyInstance
    if (sync)
        debug.pNext = &features;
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
    logf("instance 1.3, validation %s", !validation ? "off" : sync ? "on, with synchronization" : "on");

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
    adapter.vendorId = props.vendorID;
    adapter.deviceId = props.deviceID;
    adapter.driverVersion = props.driverVersion;
    std::snprintf(adapter.name, sizeof(adapter.name), "%s", props.deviceName);
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(gpu, &memory);
    for (uint32_t i = 0; i < memory.memoryHeapCount; ++i)
        if (memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
            adapter.localMemory = std::max<uint64_t>(adapter.localMemory, memory.memoryHeaps[i].size);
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
    const char* exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME};
    uint32_t extCount = 1;

    // The pipeline statistics (a check): only when asked for and offered.
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR executables{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
    const char* stats = std::getenv("BF2_REND_VK_PIPELINE_STATS");
    if (stats && *stats && std::strcmp(stats, "0") != 0)
    {
        uint32_t count = 0;
        vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> offered(count);
        vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, offered.data());
        const bool has = std::any_of(offered.begin(), offered.end(), [](const VkExtensionProperties& e) {
            return std::strcmp(e.extensionName, VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME) == 0;
        });
        if (has)
        {
            executables.pipelineExecutableInfo = VK_TRUE;
            executables.pNext = features.core.pNext;
            features.core.pNext = &executables;
            extCount = 2;
        }
        else
            logf("BF2_REND_VK_PIPELINE_STATS: the device has no %s", VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
    }

    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext = &features.core;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queueInfo;
    info.enabledExtensionCount = extCount;
    info.ppEnabledExtensionNames = exts;
    if (!check(vkCreateDevice(gpu, &info, nullptr, &device), "vkCreateDevice"))
        return false;
    if (extCount == 2)
    {
        executableProperties = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
            vkGetDeviceProcAddr(device, "vkGetPipelineExecutablePropertiesKHR"));
        executableStatistics = reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
            vkGetDeviceProcAddr(device, "vkGetPipelineExecutableStatisticsKHR"));
    }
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
    // UNORM: the menu is drawn in gamma space as authored (README, decisions).
    format = VK_FORMAT_UNDEFINED;
    for (const VkSurfaceFormatKHR& f : formats)
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            format = f.format;
            break;
        }
    if (format == VK_FORMAT_UNDEFINED)
    {
        logf("the surface offers neither B8G8R8A8_UNORM nor R8G8B8A8_UNORM in the sRGB colour space");
        return false;
    }
    return true;
}

namespace {

// The upload check's buffer contents: the M0.5 triangle's positions and colours.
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

// The upload check's texture: 64x64 RGBA8 with four mip levels. Each level is a checkerboard of
// the same eight squares across, in its own colour.
constexpr uint32_t kCheckTextureSize = 64;
constexpr uint32_t kCheckTextureMips = 4;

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
// uploaded, then destroys them. Runs once at device creation and waits for the GPU.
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
    owner.destroy(checkVertices);
    owner.destroy(checkTexture);
    checkVertices = Buffer();
    checkTexture = Texture();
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
    // Transfer source for screenshots (CommandList::copySwapchainToBuffer) where the surface allows it.
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                      (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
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
    swapchainCopyable = (info.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;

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

void Device::Impl::destroy()
{
    if (device)
    {
        vkDeviceWaitIdle(device);
        if (timer)
        {
            for (uint32_t i = 0; i < kFramesInFlight; ++i)
                timer->collect(device, (frameIndex + i) % kFramesInFlight);
            timer->destroy(device);
            delete timer;
            timer = nullptr;
        }
        destroySwapchain(VK_NULL_HANDLE);
        destroyPipelines();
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
    delete pack;
    pack = nullptr;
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
    // Kept for the device's life: pipelines are made from it whenever the renderer asks.
    std::unique_ptr<ShaderPack> pack = ShaderPack::load(packPath);
    if (!pack)
        return nullptr;

    std::unique_ptr<Impl> impl(new Impl());
    logf("shader pack %s (slangc %s, %zu modules)", pack->path().c_str(), pack->compiler().c_str(),
         pack->moduleCount());
    impl->pack = pack.release();
    impl->window = static_cast<SDL_Window*>(desc.window);
    impl->presentMode = desc.presentMode;
    if (!impl->createInstance(validationWanted()) || !impl->pickGpu() || !impl->createDevice() ||
        !impl->createResourceState() || !impl->createTable() || !impl->createFrames() || !impl->chooseFormat() ||
        !impl->buildSwapchain())
    {
        impl->destroy();
        return nullptr;
    }
    impl->rebuild = false;
    std::unique_ptr<Device> device(new Device(std::move(impl)));
    if (!device->impl_->createCheckResources(*device) || !device->impl_->checkPasses(*device) ||
        !device->impl_->checkSwizzles(*device) || !device->impl_->checkPool(*device) ||
        !device->impl_->checkStorage(*device))
        return nullptr;  // the destructor logs and cleans up
    // After the checks, so their frames are not timed.
    Impl& d = *device->impl_;
    d.timer = FrameTimer::create(d.device, d.gpu, d.queueFamily, kFramesInFlight);
    return device;
}

Device::Device(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Device::~Device()
{
    if (impl_->recording)
        logf("device destroyed while a frame was recorded; the frame is dropped");
    impl_->recording = false;
    destroy(impl_->checkVertices);
    destroy(impl_->checkTexture);
    impl_->destroyPool();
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

void Device::setTimingLabel(const char* label)
{
    if (impl_->timer)
        impl_->timer->setLabel(label);
}

void Device::addCpuTime(const char* name, double ms)
{
    if (impl_->timer)
        impl_->timer->addCpu(name, ms);
}

bool Device::timing() const
{
    return impl_->timer != nullptr;
}

const AdapterInfo& Device::adapter() const
{
    return impl_->adapter;
}

void Device::addCount(const char* name, uint64_t value)
{
    if (impl_->timer)
        impl_->timer->addCount(name, value);
}

void Device::setPresentMode(PresentMode mode)
{
    if (impl_->presentMode == mode)
        return;
    impl_->presentMode = mode;
    impl_->rebuild = true;
}

} // namespace gfx
} // namespace rendvk
