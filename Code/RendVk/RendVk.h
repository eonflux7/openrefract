// rend-rewrite: entry points of the Vulkan draw layer into the renderer image. Built only with
// BF2_REND_VK=ON (Code/RendVk/RendVk.cmake). Design and progress: docs/subsystems/renderer/.
#ifndef RENDVK_RENDVK_H
#define RENDVK_RENDVK_H

namespace rendvk {

// Logs that the renderer image was built with the Vulkan draw layer, and the instance version
// the Vulkan loader reports. The renderer's initDll calls it right after its log opens.
void announce();

} // namespace rendvk

#endif // RENDVK_RENDVK_H
