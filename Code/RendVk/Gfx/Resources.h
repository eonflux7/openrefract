// rend-rewrite: the graphics layer's resource types: handles, formats, usages and descriptions.
//
// No Vulkan types: the renderer names buffers and textures through these handles and enums only,
// and the device (Device.h) maps them to Vulkan inside the layer. Design and progress:
// docs/subsystems/renderer/ (M0.6, M0.7).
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
    r16Unorm,  // heights (M4.2)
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
    // Written by compute shaders (M4.2): a 2D texture of one layer, its mips each in the table's
    // storage binding (Device::storageDescriptor). It rests in a layout that both sampling and
    // storage writes accept, so a dispatch can write one mip while draws sample the others.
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

// Which of a sampled texture's views a shader reads (Device::descriptor).
enum class TextureView : uint8_t
{
    plain,  // the stored values, as the format and swizzle give them
    // Colour decoded from sRGB to linear when sampled, before filtering. Offered for sampled
    // textures of the 8-bit RGBA and BC1 to BC3 formats that are not colour or storage targets;
    // a texture made in an sRGB format reads the same through both views.
    srgb,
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
    // tex2D only: sampled as an array (Texture2DArray) even with one layer, for shaders that index
    // a variable number of layers (M4.3). A tex2D of more than one layer is always an array.
    bool array = false;
    Swizzle swizzle;         // for a sampled colour texture; identity otherwise
    // A sampled colour target of a format with an sRGB form gets the sRGB view too (M6.4: SMAA's
    // input), at the cost of the compression a target of one format may get. Sampled textures that
    // are not targets always have it.
    bool srgbView = false;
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

// A depth, stencil or sampler comparison (the reference against the stored value).
enum class CompareOp : uint8_t
{
    never,
    less,
    equal,
    lessEqual,
    greater,
    notEqual,
    greaterEqual,
    always,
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
    // Adds the device's detail bias (Device::setDetailBias) to mipBias (M6.4): for the samplers of
    // surface textures, which temporal anti-aliasing sharpens by sampling finer mips.
    bool detailBias = false;
    // A comparison sampler (M6.6, depth textures): a sample compares the reference value with each
    // texel by `compareOp` and filters the results. Shaders read it from the table's comparison view
    // (Shaders/bindless.slang, g_compareSamplers) at the same index.
    bool compare = false;
    CompareOp compareOp = CompareOp::lessEqual;
};

inline bool operator==(const SamplerDesc& a, const SamplerDesc& b)
{
    return a.magFilter == b.magFilter && a.minFilter == b.minFilter && a.mipFilter == b.mipFilter &&
           a.addressU == b.addressU && a.addressV == b.addressV && a.addressW == b.addressW &&
           a.border == b.border && a.maxAnisotropy == b.maxAnisotropy && a.mipBias == b.mipBias &&
           a.minLod == b.minLod && a.detailBias == b.detailBias && a.compare == b.compare &&
           (!a.compare || a.compareOp == b.compareOp);
}

// A range of the device's geometry pool (Device::allocate): vertices or indices that live as long
// as their owner, in one of a few large gpu buffers. Shaders read it through the bindless table
// (`descriptor`, `offset`; Shaders/bindless.slang, vertex pulling); index data is bound with
// CommandList::setIndexBuffer(buffer, offset, ...). The default value is the null range.
struct PoolRange
{
    Buffer buffer;            // the pool block holding the range
    uint32_t descriptor = 0;  // the block's index in the table's buffer binding
    uint64_t offset = 0;      // where the range starts in the block
    uint64_t size = 0;        // the bytes asked for
    explicit operator bool() const { return static_cast<bool>(buffer); }
};

// The geometry pool's state (Device::poolStats).
struct PoolStats
{
    uint32_t blocks = 0;      // gpu buffers the pool holds
    uint64_t blockBytes = 0;  // their size
    uint32_t ranges = 0;      // ranges allocated and not freed
    uint64_t usedBytes = 0;   // bytes those ranges and freed ranges the GPU may still read occupy
    uint64_t peakBytes = 0;   // the most usedBytes has been
};

// How a vertex element is stored, for the vertex-pulling helpers in Shaders/bindless.slang
// (loadElement). The values are the ones mesh files store for their vertex elements (D3D9's
// D3DDECLTYPE), so a file's element type is passed to a shader unchanged. Every type decodes to a
// float4 whose missing components are 0, 0, 0, 1.
enum class VertexElement : uint8_t
{
    float1 = 0,
    float2 = 1,
    float3 = 2,
    float4 = 3,
    colour = 4,     // D3DCOLOR: bytes blue, green, red, alpha; read as red, green, blue, alpha in 0..1
    ubyte4 = 5,     // four unsigned bytes, not normalised
    short2 = 6,     // signed 16-bit, not normalised
    short4 = 7,
    ubyte4n = 8,    // four unsigned bytes in 0..1
    short2n = 9,    // signed 16-bit in -1..1 (divided by 32767)
    short4n = 10,
    ushort2n = 11,  // unsigned 16-bit in 0..1
    ushort4n = 12,
    udec3 = 13,     // three unsigned 10-bit fields (x in the low bits), not normalised
    dec3n = 14,     // three signed 10-bit fields in -1..1 (divided by 511)
    half2 = 15,     // two 16-bit floats
    half4 = 16,
    unused = 17,    // no data: reads as 0, 0, 0, 1
};

// The most a TransientAllocation's uniform buffer reaches (every GPU's maxUniformBufferRange allows it).
constexpr uint32_t kUniformRangeBytes = 65536;

// Memory for the frame being built (Device::transient).
struct TransientAllocation
{
    void* data = nullptr;  // CPU address, write-only; null if the allocation failed
    uint64_t address = 0;  // GPU address of the same bytes
    Buffer buffer;         // the block holding them, for binding as vertex, index or indirect data
    uint64_t offset = 0;   // their offset in `buffer`
    // The bindless table's uniform-buffer index (binding 8) that starts at these bytes and reaches 64
    // KiB or the block's end; 0 if none does (an allocation not aligned to 256 bytes) (M6.11).
    uint32_t uniform = 0;
    explicit operator bool() const { return data != nullptr; }
};

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_RESOURCES_H
