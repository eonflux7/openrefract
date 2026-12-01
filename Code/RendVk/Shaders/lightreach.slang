// rend-rewrite M6.7: whether any of the frame's listed local lights reaches a box, for the culling
// passes that choose between a surface's lit and unlit pipelines (GpuScene's cull.slang, the ground's
// groundpasses.slang; Scene.h, LightReach). An unlit pipeline leaves the light walk
// (locallight.slang) out, and with it the registers the walk holds. The test is conservative: a light
// reaches a box when its sphere (its range) meets the box; a baked-fallback light only where the box
// also comes within the fade distance of the camera, beyond which its weight is 0
// (locallight.slang, localBakedFade). Imported; no entry points of its own. Native (README, Rules).
// Design: docs/rend-rewrite/ (M6.7).
module lightreach;

import bindless;
import froxel;

#include "Lights/Blocks.h"

// Scene.h, LightReach.
public struct LightReach
{
    public uint buffer;  // the lights' rows (LocalLight), 0 for none
    public uint offset;
    public uint count;
    public float fadeDistance;
};

// Whether a light of `r` reaches the box at `centre` with half extents `reach`; `camera` the scene
// camera's position.
public bool lightReaches(LightReach r, float3 camera, float3 centre, float3 reach)
{
    if (r.buffer == 0 || r.count == 0)
        return false;
    const float3 fromCamera = max(abs(camera - centre) - reach, 0.0);
    const bool nearCamera = dot(fromCamera, fromCamera) < r.fadeDistance * r.fadeDistance;
    for (uint k = 0; k < r.count; ++k)
    {
        const uint at = r.offset + k * 64;
        const float4 position = asfloat(g_buffers[r.buffer].Load4(at));
        if (!nearCamera && (g_buffers[r.buffer].Load(at + 52) & kLocalLightBakedFallback) != 0)
            continue;
        const float3 e = max(abs(position.xyz - centre) - reach, 0.0);
        if (dot(e, e) < position.w * position.w)
            return true;
    }
    return false;
}
