// rend-rewrite: see RendVk.h.
#include "RendVk.h"

#include "../RendDX9Abi/Frontier.h"

#include <vulkan/vulkan.h>

#include <cstdio>

namespace rendvk {

void announce()
{
    uint32_t version = 0;
    const VkResult result = vkEnumerateInstanceVersion(&version);
    char line[160];
    if (result == VK_SUCCESS)
        std::snprintf(line, sizeof(line),
                      "[rend-vk] renderer flavour: Vulkan draw layer (prototype); loader instance %u.%u.%u",
                      VK_API_VERSION_MAJOR(version), VK_API_VERSION_MINOR(version),
                      VK_API_VERSION_PATCH(version));
    else
        std::snprintf(line, sizeof(line),
                      "[rend-vk] renderer flavour: Vulkan draw layer (prototype); "
                      "vkEnumerateInstanceVersion failed (%d)",
                      static_cast<int>(result));

    std::fprintf(stderr, "%s\n", line);
    std::fflush(stderr);
    renddx9abi::logf("%s", line);
}

} // namespace rendvk
