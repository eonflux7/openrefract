// rend-rewrite M3.4: the lighting's start-up check (Light/Check.cpp), run once by light::prepare.
//
// It fills the capture cube with known environments, filters them as a capture is filtered, and
// shades surfaces with Shaders/lighting.slang: a white furnace (a uniform environment, which every
// white or metallic surface must reflect whole, at any roughness), a sky above a black ground
// (whose irradiance is known in closed form), the DFG table against an integration in C++, and the
// sun and the environment on a few known materials against the same model evaluated in C++. It
// logs the result and aborts the client on a difference, since the shading would be wrong.
#ifndef RENDVK_LIGHT_CHECK_H
#define RENDVK_LIGHT_CHECK_H

#include "../Gfx/Resources.h"

namespace rendvk {
namespace light {

void runCheck();

// The DFG table (Environment.cpp), which the check reads back.
gfx::Texture dfgTable();

} // namespace light
} // namespace rendvk

#endif // RENDVK_LIGHT_CHECK_H
