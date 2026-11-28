// rend-rewrite M3.3: the material system's start-up check (Check.cpp). Material.cpp's prepare()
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

} // namespace material
} // namespace rendvk

#endif // RENDVK_MATERIAL_CHECK_H
