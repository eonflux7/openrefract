// rend-rewrite M6.10: retail post-production in the Vulkan build. Retail layer (README, Rules).
// Design: docs/subsystems/renderer/ (M6.10).
#ifndef RENDVK_ADAPTER_POSTPRODUCTION_H
#define RENDVK_ADAPTER_POSTPRODUCTION_H

namespace rendvk {
namespace retail {

// From the world half each frame before the scene ends: reads the post-production object's TV and
// tinnitus state and sets this frame's native screen effects (Post/Post.h). Advances and ends the
// tinnitus as retail's draw did, so the object's active test turns off when it is over. Does nothing
// while no object is published.
void postProductionFrame();

} // namespace retail
} // namespace rendvk

#endif // RENDVK_ADAPTER_POSTPRODUCTION_H
