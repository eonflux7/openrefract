// rend-rewrite M6.12: the game's video options drive the native systems. Retail layer (README,
// Rules). Design: docs/subsystems/renderer/ (M6.12).
#ifndef RENDVK_ADAPTER_VIDEOOPTIONS_H
#define RENDVK_ADAPTER_VIDEOOPTIONS_H

namespace rendvk {
namespace retail {

// The frame's one call, from the world half before the scene begins: reads the renderer's video
// options and hands each one that changed since the last call to its native system (the sun's
// shadows, the lights, the pixel cull, the samplers' anisotropy, the anti-aliasing). A setting whose
// environment variable is set (BF2_REND_VK_SHADOWS, _LIGHTS, _CULL_PIXELS, _ANISOTROPY,
// _ANTI_ALIASING) is pinned by it and the option is ignored for it.
void videoOptionsUpdate();

} // namespace retail
} // namespace rendvk

#endif // RENDVK_ADAPTER_VIDEOOPTIONS_H
