// rend-rewrite M6.9: the sun flare as a native glare sprite (Glare/Glare.h). Retail layer (README,
// Rules). Design: docs/subsystems/renderer/ (M6.9).
#ifndef RENDVK_ADAPTER_FLARE_H
#define RENDVK_ADAPTER_FLARE_H

#include "../Gfx/Device.h"

namespace rendvk {
namespace retail {

// The flare as the Vulkan SkyDome::drawFlare finds it (Sky/SkyDomeFlareDraw.inc), already converted.
struct Flare
{
    float direction[3] = {0.0f, 0.0f, 0.0f};  // from the viewer towards the flare
    float halfAngle = 0.0f;                   // the tangent of half the angle the sprite spans
    gfx::Texture texture;
    float luminance = 0.0f;                   // cd/m2 per unit of the texture's linear colour
    float angleFadeScale = 0.0f;              // glare::Desc's angle fade
    float angleFadeOffset = 0.0f;
};

// From the world half each frame before the sky's flare pass: the flare is hidden unless that pass
// sets it this frame.
void flareFrame();

// Shows the flare as `flare` describes it this frame.
void flareSet(const Flare& flare);

} // namespace retail
} // namespace rendvk

#endif // RENDVK_ADAPTER_FLARE_H
