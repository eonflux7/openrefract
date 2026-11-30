// rend-rewrite M5.7: the compiled roads' frame call (Adapter/Roads.cpp). Retail layer (README, Rules).
#ifndef RENDVK_ADAPTER_ROADS_H
#define RENDVK_ADAPTER_ROADS_H

namespace rendvk {
namespace retail {

// The frame's one call for the roads, from the world half where retail's road pass was: places each
// compiled road's writer in the ground overlay when it is new or its transform changed, rebuilds the
// roads' materials when a texture got an image (and has the overlay redraw), and switches the overlay
// with `on` (the road pass's switch and the renderer's drawRoads).
void roadsRender(bool on);

} // namespace retail
} // namespace rendvk

#endif // RENDVK_ADAPTER_ROADS_H
