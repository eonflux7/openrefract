// rend-rewrite M3.3, M3.4: the types that headers shared by C++ and Slang are written in.
//
// A shared header (Material/Blocks.h, Light/Blocks.h) is valid C++ and Slang: it declares structs
// whose fields are float4, uint4 or int4, each a 16-byte row, so the layout is the same under every
// buffer layout rule, and integer constants. C++ sees the row types defined here in rendvk::gpu;
// Slang has them built in. RVK_PUBLIC marks declarations that Slang modules export.
#ifndef RENDVK_GFX_SHADER_SHARED_H
#define RENDVK_GFX_SHADER_SHARED_H

#ifdef __cplusplus
#include <cstdint>
namespace rendvk {
namespace gpu {
typedef uint32_t uint;
struct alignas(16) float4
{
    float x, y, z, w;
};
struct alignas(16) uint4
{
    uint32_t x, y, z, w;
};
struct alignas(16) int4
{
    int32_t x, y, z, w;
};
} // namespace gpu
} // namespace rendvk
#define RVK_PUBLIC
#else
#define RVK_PUBLIC public
#endif

#endif // RENDVK_GFX_SHADER_SHARED_H
