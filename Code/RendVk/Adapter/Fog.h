// rend-rewrite M6.8: the level's fog as the native fog (Fog/Fog.h). Retail layer (README, Rules).
// Design: docs/subsystems/renderer/ (M6.8).
#ifndef RENDVK_ADAPTER_FOG_H
#define RENDVK_ADAPTER_FOG_H

namespace rendvk {
namespace retail {

// The frame's one call, from the world half before the scene begins, after retail's fog update
// (postProductionUpdateFog): the fog retail would draw this frame, converted and handed over
// (fog::set). `range` is the view's range in metres, for the log.
void fogUpdate(float range);

} // namespace retail
} // namespace rendvk

#endif // RENDVK_ADAPTER_FOG_H
