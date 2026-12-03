// rend-rewrite M6.9: the sun flare as a native glare sprite; see Flare.h. Retail layer (README, Rules).
// Design: docs/subsystems/renderer/ (M6.9).
#include "Flare.h"

#include "../Glare/Glare.h"

#include <cmath>
#include <cstdio>

namespace rendvk {
namespace retail {

namespace {

// The share of the sprite's side over which its visibility is measured: retail's occlusion query
// counts the flare texture's texels above an alpha of 50, its bright core (from 0.07 to 0.25 of the
// half side on the vanilla textures). [CHOSEN] for the flare and the glows alike.
constexpr float kTestShare = 0.2f;

glare::SpriteId g_sprite;
bool g_logged = false;
float g_loggedDirection[3] = {};

} // namespace

void flareFrame()
{
    glare::setShown(g_sprite, false);
}

void flareSet(const Flare& flare)
{
    glare::Desc d;
    d.atInfinity = true;
    for (int i = 0; i < 3; ++i)
        d.position[i] = flare.direction[i];
    d.halfSize = flare.halfAngle;
    d.testRadius = flare.halfAngle * kTestShare;
    d.texture = flare.texture;
    d.colour[0] = d.colour[1] = d.colour[2] = flare.luminance;
    d.angleFadeScale = flare.angleFadeScale;
    d.angleFadeOffset = flare.angleFadeOffset;
    if (!glare::alive(g_sprite))
        g_sprite = glare::add(d);
    else
        glare::set(g_sprite, d);
    glare::setShown(g_sprite, true);

    // Where the flare sits, logged whenever it moves.
    if (!g_logged || flare.direction[0] != g_loggedDirection[0] || flare.direction[1] != g_loggedDirection[1] ||
        flare.direction[2] != g_loggedDirection[2])
    {
        g_logged = true;
        for (int i = 0; i < 3; ++i)
            g_loggedDirection[i] = flare.direction[i];
        const float* v = flare.direction;
        const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        const float elevation = length > 0.0f ? std::asin(v[1] / length) * 57.2957795f : 0.0f;
        std::fprintf(stderr,
                     "[rend-vk] flare: towards %.3f/%.3f/%.3f (elevation %.1f degrees), half angle %.2f degrees, "
                     "%.0f cd/m2 per unit, angle fade x%.2f%+.2f\n",
                     v[0], v[1], v[2], elevation, std::atan(flare.halfAngle) * 57.2957795f, flare.luminance,
                     flare.angleFadeScale, flare.angleFadeOffset);
        std::fflush(stderr);
    }
}

} // namespace retail
} // namespace rendvk
