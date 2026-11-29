// rend-rewrite M3.3, M3.10: the material system's start-up checks (Check.cpp, TerrainCheck.cpp). Material.cpp's prepare()
// runs it once per process.
#ifndef RENDVK_MATERIAL_CHECK_H
#define RENDVK_MATERIAL_CHECK_H

namespace rendvk {
namespace material {

// Creates standard-surface instances with known textures and parameters, evaluates them on the
// GPU through the material buffer and the model's pipelines (Shaders/materialcheck.slang), reads
// the results back and compares them with the formulas evaluated here. Logs the outcome; on a
// mismatch, logs each difference and aborts, since C++ and the shaders then disagree on the blocks.
// Does nothing without a graphics device.
void runCheck();

// The same for the terrain surface (TerrainCheck.cpp, Shaders/terrainsurfacecheck.slang): cases
// with 1x1 textures, so each texture reads one known texel, that cover the layers and their
// weights, the triplanar planes, the fade, the normal maps' frames and the variation terms.
void runTerrainCheck();

} // namespace material
} // namespace rendvk

#endif // RENDVK_MATERIAL_CHECK_H
