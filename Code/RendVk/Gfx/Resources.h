// rend-rewrite: the graphics layer's resource types: handles, formats, usages and descriptions.
//
// No Vulkan types: the renderer names buffers and textures through these handles and enums only,
// and the device (Device.h) maps them to Vulkan inside the layer. Design and progress:
// docs/rend-rewrite/ (M0.6, M0.7).
#ifndef RENDVK_GFX_RESOURCES_H
#define RENDVK_GFX_RESOURCES_H

#include <cstdint>

namespace rendvk {
namespace gfx {

// A buffer or texture owned by the device. The default value is the null handle. A handle stays
// unique after its resource is destroyed: the device refuses a stale handle instead of reaching a
// newer resource in the same slot.
struct Buffer
{
    uint32_t index = 0;
    uint32_t generation = 0;  // 0 only for the null handle
    explicit operator bool() const { return generation != 0; }
};

struct Texture
{
    uint32_t index = 0;
    uint32_t generation = 0;
    explicit operator bool() const { return generation != 0; }
};

// Pixel formats. Names list the components in memory order for byte formats and from the most
// significant bit for the packed 16-bit ones, as Vulkan does. The D3D9 formats that BF2 content
// uses map as: A8R8G8B8 and X8R8G8B8 to bgra8, R5G6B5 to r5g6b5, A1R5G5B5 and X1R5G5B5 to
// a1r5g5b5, A4R4G4B4 to b4g4r4a4, L8 and A8 to r8, A8L8 to rg8, DXT1/3/5 to bc1/bc2/bc3; the
// formats without alpha, the luminance and alpha formats and A4R4G4B4 are read through a Swizzle.
enum class Format : uint8_t
{
    undefined,
    r8Unorm,
    rg8Unorm,
    rgba8Unorm,
    rgba8Srgb,
    bgra8Unorm,
    bgra8Srgb,
    r5g6b5Unorm,
    a1r5g5b5Unorm,
    b4g4r4a4Unorm,
    rgb10a2Unorm,
    r16Float,
    rg16Float,
    rgba16Float,
    r32Float,
    rg32Float,
    rgba32Float,
    bc1Unorm,
    bc1Srgb,
    bc2Unorm,
    bc2Srgb,
    bc3Unorm,
    bc3Srgb,
    bc4Unorm,
    bc5Unorm,
    d16Unorm,
    d24UnormS8,  // not offered by every GPU; createTexture refuses it where it is missing
    d32Float,
    d32FloatS8,
    count,
};

// Bytes per block and block size in texels: 1x1 for uncompressed formats, 4x4 for BC formats.
struct FormatInfo
{
    uint32_t blockBytes;
    uint32_t blockWidth;
    uint32_t blockHeight;
    bool depth;
    bool stencil;
};

// Null for Format::undefined and out-of-range values.
const FormatInfo* formatInfo(Format format);

// The memory a buffer lives in.
enum class Memory : uint8_t
{
    gpu,       // device-local; filled with Device::upload through staging memory
    upload,    // host-visible, written sequentially by the CPU and read by the GPU; always mapped
    readback,  // host-visible and cached, written by the GPU and read by the CPU; always mapped
};

// Usage flags, combined with |. Every buffer can also be reached by its device address
// (Device::address) and be a copy source and destination.
enum class BufferUsage : uint32_t
{
    none = 0,
    vertex = 1u << 0,
    index = 1u << 1,
    uniform = 1u << 2,
    storage = 1u << 3,
    indirect = 1u << 4,
};

// Usage flags, combined with |. A sampled texture can be filled with Device::upload and rests in a
// shader-readable layout between uploads.
enum class TextureUsage : uint32_t
{
    none = 0,
    sampled = 1u << 0,
    colorTarget = 1u << 1,
    depthTarget = 1u << 2,
    storage = 1u << 3,
    copySource = 1u << 4,
};

constexpr BufferUsage operator|(BufferUsage a, BufferUsage b)
{
    return static_cast<BufferUsage>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
constexpr bool has(BufferUsage set, BufferUsage flag)
{
    return (static_cast<uint32_t>(set) & static_cast<uint32_t>(flag)) != 0;
}
constexpr TextureUsage operator|(TextureUsage a, TextureUsage b)
{
    return static_cast<TextureUsage>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
constexpr bool has(TextureUsage set, TextureUsage flag)
{
    return (static_cast<uint32_t>(set) & static_cast<uint32_t>(flag)) != 0;
}

struct BufferDesc
{
    uint64_t size = 0;  // bytes, at least 1
    BufferUsage usage = BufferUsage::none;
    Memory memory = Memory::gpu;
    const char* name = nullptr;  // shown in validation messages; may be null
};

// Where a sampled view's component comes from. `identity` is the same component; Vulkan's
// convention (VkComponentSwizzle).
enum class Component : uint8_t
{
    identity,
    zero,
    one,
    r,
    g,
    b,
    a,
};

// How a sampled texture's components are read: for example {r, r, r, one} reads an r8 texture as
// luminance, {zero, zero, zero, r} as alpha only. Applies to the sampled view only; passes and
// copies see the stored components.
struct Swizzle
{
    Component r = Component::identity;
    Component g = Component::identity;
    Component b = Component::identity;
    Component a = Component::identity;
};

enum class TextureType : uint8_t
{
    tex2D,
    cube,  // layers must be 6
    tex3D,
};

struct TextureDesc
{
    TextureType type = TextureType::tex2D;
    Format format = Format::undefined;
    TextureUsage usage = TextureUsage::sampled;
    uint32_t width = 1;
    uint32_t height = 1;
    uint32_t depth = 1;      // tex3D only; 1 otherwise
    uint32_t mipLevels = 1;  // at least 1, at most the full chain
    uint32_t layers = 1;     // array layers; 6 for a cube
    Swizzle swizzle;         // for a sampled colour texture; identity otherwise
    const char* name = nullptr;
};

enum class Filter : uint8_t
{
    nearest,
    linear,
};

enum class MipFilter : uint8_t
{
    none,  // mip 0 only
    nearest,
    linear,
};

enum class AddressMode : uint8_t
{
    wrap,
    mirror,
    clamp,
    border,
};

enum class BorderColour : uint8_t
{
    transparentBlack,
    opaqueBlack,
    opaqueWhite,
};

// How a shader samples a texture. Samplers live in the bindless table (Device::sampler); the
// default value is the table's sampler 0.
struct SamplerDesc
{
    Filter magFilter = Filter::linear;
    Filter minFilter = Filter::linear;
    MipFilter mipFilter = MipFilter::linear;
    AddressMode addressU = AddressMode::wrap;
    AddressMode addressV = AddressMode::wrap;
    AddressMode addressW = AddressMode::wrap;
    BorderColour border = BorderColour::transparentBlack;
    uint8_t maxAnisotropy = 1;  // 1 is off; clamped to what the GPU offers
    float mipBias = 0.0f;
    float minLod = 0.0f;        // the most detailed level sampled
};

inline bool operator==(const SamplerDesc& a, const SamplerDesc& b)
{
    return a.magFilter == b.magFilter && a.minFilter == b.minFilter && a.mipFilter == b.mipFilter &&
           a.addressU == b.addressU && a.addressV == b.addressV && a.addressW == b.addressW &&
           a.border == b.border && a.maxAnisotropy == b.maxAnisotropy && a.mipBias == b.mipBias &&
           a.minLod == b.minLod;
}

// Memory for the frame being built (Device::transient).
struct TransientAllocation
{
    void* data = nullptr;  // CPU address, write-only; null if the allocation failed
    uint64_t address = 0;  // GPU address of the same bytes
    Buffer buffer;         // the block holding them, for binding as vertex, index or indirect data
    uint64_t offset = 0;   // their offset in `buffer`
    explicit operator bool() const { return data != nullptr; }
};

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_RESOURCES_H
