// rend-rewrite M5.4: coverage-preserving mips for cut-out textures.
//
// A cut-out surface discards the texels whose alpha falls below its cutoff. Box-filtered mips
// average alpha, so a texture's coverage at the cutoff shrinks mip by mip and leaves thin out with
// distance. This step rescales each mip's alpha so that the share of its texels at or above the
// cutoff is the top level's (Castano's coverage-preserving mips): for mip m, the alpha a_m above
// which that share of its texels lies is found from a histogram of its alpha, and every texel's
// alpha is multiplied by cutoff / a_m and clamped to 1. The top level is kept as it is.
//
// It runs on the GPU, before the scene pass, on textures that cut-out materials queue: each mip is
// copied into a buffer as stored, its alpha decoded, counted and rewritten there (BC3 alpha blocks
// re-encoded, BC2 alpha quantised again, the alpha byte of 8-bit RGBA and BGRA replaced; colour is
// kept bit for bit) and copied back. BC1's one-bit alpha and other formats are left as they are,
// logged once per texture. A texture is done once per image: a reload gives it a new image and
// handle, and its material queues it again. A texture queued again with a different cutoff keeps
// the first, logged once.
//
// Native (README, Rules): any cut-out content can use it. Not thread-safe: the render thread only.
// Design: docs/subsystems/renderer/ (M5.4, M5 decision 13).
#ifndef RENDVK_TEXTURE_COVERAGE_H
#define RENDVK_TEXTURE_COVERAGE_H

#include "../Gfx/Device.h"

namespace rendvk {
namespace coverage {

// Queues `texture` to keep its coverage at alpha `cutoff` (the texel alpha a material discards
// below). `name` (may be null) names it in logs. Does nothing for the null handle, a cutoff outside
// (0, 1), or a texture already queued or done with the same cutoff.
void preserve(gfx::Texture texture, float cutoff, const char* name);

// Records the queued textures' work on `cmd`, outside a pass: before the scene pass that first
// samples them (scene::begin). At most kPerFrame textures a frame; the rest wait.
constexpr uint32_t kPerFrame = 32;
void update(gfx::CommandList& cmd);

// Makes the pipelines and runs the start-up check: known BC3 and RGBA8 textures whose mips lose
// coverage are rewritten, read back and decoded; each mip of 256 texels or more must cover the top
// level's share within 0.03, and colour must be kept bit for bit. The
// client aborts otherwise. Logs `[rend-vk] coverage: check: ...`. Called with the scene's prepare,
// when the graphics device exists.
void prepare();

// Forgets the pipelines (the device is going). The queue and the textures done stay, so no texture
// is rewritten twice.
void release();

} // namespace coverage
} // namespace rendvk

#endif // RENDVK_TEXTURE_COVERAGE_H
