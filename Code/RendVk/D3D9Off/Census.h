// rend-rewrite: the draw census (M1.1, docs/rend-rewrite/progress/m1-menu.md), extended to
// resource creation and locks for the world census (M2.1, progress/m2-map.md).
//
// Off unless BF2_REND_VK_CENSUS=<file> is set. The stand-in then records every draw, clear, copy
// and render-target change, every texture and buffer creation and every lock, with the call stack
// that reached it, the effect technique and pass in use (reported by the effect runtime through
// rendvk_census_pass), and the render target or resource it concerns. Since M6.15 it also records
// the state setters (render, sampler and stage states, viewport, scissor, transforms, shaders and
// their constants, streams), without a target, to name who still sets D3D9 state. Calls with the
// same stack, technique and target form one path; each path keeps its call count per presented
// frame and the bytes its calls created or locked. At exit, and every 1000 frames, the paths are
// written to the file, with each stack as module offsets; tools/rendvk/census.py resolves the
// stacks and prints the table.
#ifndef RENDVK_D3D9OFF_CENSUS_H
#define RENDVK_D3D9OFF_CENSUS_H

namespace rendvk {
namespace d3d9off {
namespace census {

// True when BF2_REND_VK_CENSUS names an output file.
bool enabled();

// One call of `method`, landing on `target` (a short description, or null when the call has no
// target), creating or locking `bytes` bytes (0 for draws and copies). Captures the caller's
// stack; call only when enabled().
void record(const char* method, const char* target, unsigned long long bytes = 0);

// Ends the current frame; called by Present.
void present();

} // namespace census
} // namespace d3d9off
} // namespace rendvk

// Called by the effect runtime (Platform/Gfx/Metal/Effect.cpp) at BeginPass with the effect's
// cache key, the technique name and the pass index, and at EndPass and End with null.
extern "C" void rendvk_census_pass(const char* effect, const char* technique, unsigned pass);

#endif // RENDVK_D3D9OFF_CENSUS_H
