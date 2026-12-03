// rend-rewrite M6.7: the engine's light sources as native lights (Lights/Lights.h). Retail layer
// (README, Rules). Design: docs/subsystems/renderer/ (M6.7).
#ifndef RENDVK_ADAPTER_LIGHTS_H
#define RENDVK_ADAPTER_LIGHTS_H

namespace rendvk {
namespace retail {

// The frame's one call, from the world half after the scene walk and before the scene begins: every
// point and spot light the light manager owns, converted and handed over (lights::submit).
void lightsUpdate();

} // namespace retail
} // namespace rendvk

#endif // RENDVK_ADAPTER_LIGHTS_H
