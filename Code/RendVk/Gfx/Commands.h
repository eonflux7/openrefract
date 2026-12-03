// rend-rewrite: the graphics layer's pass and pipeline descriptions.
//
// No Vulkan types: the renderer describes render passes, pipelines and draw state with these
// structs and enums, and the device (Device.h) maps them to Vulkan inside the layer. Design and
// progress: docs/subsystems/renderer/ (M1.2).
#ifndef RENDVK_GFX_COMMANDS_H
#define RENDVK_GFX_COMMANDS_H

#include "Resources.h"

#include <cstdint>

namespace rendvk {
namespace gfx {

constexpr uint32_t kMaxColourTargets = 4;
constexpr uint32_t kMaxVertexBindings = 4;
constexpr uint32_t kMaxVertexAttributes = 8;

struct Colour
{
    float r, g, b, a;
};

// A rectangle in pixels, origin at the top left.
struct Rect
{
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

// Maps normalised device coordinates to pixels: x -1 is the left edge, y -1 the top edge
// (Vulkan's convention; a D3D-style projection flips y in its shader).
struct Viewport
{
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float minDepth = 0.0f;
    float maxDepth = 1.0f;
};

// ------------------------------------------------------------------------------------ passes

// What a pass does with an attachment's contents when it starts. Every pass stores what it drew.
enum class LoadOp : uint8_t
{
    load,     // keep them
    clear,    // set them to the attachment's clear value
    discard,  // they are undefined; for targets the pass covers completely
};

// A colour target: one mip level and layer of a 2D or cube texture created with
// TextureUsage::colorTarget, or the swapchain image of the frame being built.
struct ColourAttachment
{
    Texture texture;
    bool swapchain = false;  // draw into the frame's swapchain image; `texture` is ignored
    uint32_t mip = 0;        // the texture's mip level and layer (cube face) drawn into
    uint32_t layer = 0;
    LoadOp load = LoadOp::load;
    Colour clear{0.0f, 0.0f, 0.0f, 0.0f};
};

// A depth (and stencil) target: a texture created with TextureUsage::depthTarget. The null handle
// means the pass has none. The stencil fields are ignored for a format without stencil.
struct DepthAttachment
{
    Texture texture;
    uint32_t layer = 0;  // the array layer drawn into (since M6.6: one shadow cascade of an array)
    LoadOp depthLoad = LoadOp::load;
    LoadOp stencilLoad = LoadOp::load;
    float clearDepth = 1.0f;
    uint8_t clearStencil = 0;
    // Tested but never written (since M5.9): the pass binds it in the read-only depth layout, where a
    // depth target made with TextureUsage::sampled also rests, so the pass's draws may sample it
    // (Device::descriptor) while they test against it. Its loads must be `load`, and no pipeline
    // drawn in the pass may write depth or stencil.
    bool readOnly = false;
};

// The render area is the size of the first colour target at its mip level (of the depth target if
// there is no colour target); every other attachment must be at least that large.
struct PassDesc
{
    ColourAttachment colour[kMaxColourTargets];
    uint32_t colourCount = 0;
    DepthAttachment depth;
    const char* name = nullptr;  // shown in validation messages and logs; may be null
};

// One mip level and layer of a texture, or the frame's swapchain image, and a rectangle in it
// (CommandList::blit).
struct BlitRegion
{
    Texture texture;
    bool swapchain = false;  // the frame's swapchain image; `texture`, `mip` and `layer` are ignored
    uint32_t mip = 0;
    uint32_t layer = 0;
    Rect rect;
};

// A clear inside an open pass (CommandList::clear).
struct ClearValues
{
    bool colour = false;  // every colour attachment of the pass
    Colour colourValue{0.0f, 0.0f, 0.0f, 0.0f};
    bool depth = false;
    float depthValue = 1.0f;
    bool stencil = false;
    uint8_t stencilValue = 0;
};

// --------------------------------------------------------------------------------- pipelines

// A pipeline made by Device::createPipeline. The default value is the null handle. Pipelines live
// as long as the device.
struct Pipeline
{
    uint32_t index = 0;  // 0 only for the null handle
    explicit operator bool() const { return index != 0; }
};

enum class Topology : uint8_t
{
    triangleList,
    triangleStrip,
    lineList,
    lineStrip,
    pointList,
};

enum class CullMode : uint8_t
{
    none,
    front,
    back,
};

enum class FrontFace : uint8_t
{
    clockwise,  // as D3D9 has it by default
    counterClockwise,
};

// Vertex attribute formats. The 8-bit formats are read as unsigned normalised values; bgra8Unorm
// is a D3DCOLOR (bytes blue, green, red, alpha), seen by the shader as red, green, blue, alpha.
enum class VertexFormat : uint8_t
{
    float1,
    float2,
    float3,
    float4,
    rgba8Unorm,
    bgra8Unorm,
    short2,
    short4,
};

struct VertexBinding
{
    uint32_t stride = 0;
    bool perInstance = false;
};

struct VertexAttribute
{
    uint32_t location = 0;  // the shader input's [[vk::location]]
    uint32_t binding = 0;
    VertexFormat format = VertexFormat::float4;
    uint32_t offset = 0;
};

enum class BlendFactor : uint8_t
{
    zero,
    one,
    srcColour,
    invSrcColour,
    srcAlpha,
    invSrcAlpha,
    dstAlpha,
    invDstAlpha,
    dstColour,
    invDstColour,
    srcAlphaSaturate,
    constant,  // CommandList::setBlendConstants
    invConstant,
    // The fragment shader's second output of colour target 0 (dual-source blending, M5.11): only for a
    // pipeline with one colour target, whose fragment entry writes SV_Target0 with index 1 as well.
    src1Colour,
    invSrc1Colour,
    src1Alpha,
    invSrc1Alpha,
};

enum class BlendOp : uint8_t
{
    add,
    subtract,         // source minus destination
    reverseSubtract,  // destination minus source
    min,
    max,
};

// Bits of BlendState::writeMask, the same values as D3DCOLORWRITEENABLE.
enum : uint8_t
{
    kWriteRed = 1,
    kWriteGreen = 2,
    kWriteBlue = 4,
    kWriteAlpha = 8,
    kWriteAll = 15,
};

struct BlendState
{
    bool enable = false;
    BlendFactor srcColour = BlendFactor::one;
    BlendFactor dstColour = BlendFactor::zero;
    BlendOp colourOp = BlendOp::add;
    BlendFactor srcAlpha = BlendFactor::one;
    BlendFactor dstAlpha = BlendFactor::zero;
    BlendOp alphaOp = BlendOp::add;
    uint8_t writeMask = kWriteAll;
};

enum class StencilOp : uint8_t
{
    keep,
    zero,
    replace,
    incrementClamp,
    decrementClamp,
    invert,
    incrementWrap,
    decrementWrap,
};

struct StencilFace
{
    StencilOp fail = StencilOp::keep;
    StencilOp depthFail = StencilOp::keep;
    StencilOp pass = StencilOp::keep;
    CompareOp compare = CompareOp::always;
};

// The stencil reference value and masks are set while drawing (CommandList::setStencil), not here.
struct DepthStencilState
{
    bool depthTest = false;
    bool depthWrite = false;
    CompareOp depthCompare = CompareOp::lessEqual;
    bool stencilTest = false;
    StencilFace front;
    StencilFace back;
};

// Everything a pipeline is made from. Pipelines are made while the device is created or a level
// loads (Device::createPipeline), never at first draw.
struct PipelineDesc
{
    // The shader pack module (a Shaders/*.slang file's name) and its entry points. A null fragment
    // entry makes a pipeline without a fragment stage, for depth or stencil only.
    const char* module = nullptr;
    const char* vertexEntry = "vsMain";
    const char* fragmentEntry = "psMain";

    // Vertex input. With no attributes the vertex shader reads its vertices itself, through a
    // buffer index or address in its push constants.
    VertexBinding bindings[kMaxVertexBindings];
    uint32_t bindingCount = 0;
    VertexAttribute attributes[kMaxVertexAttributes];
    uint32_t attributeCount = 0;

    Topology topology = Topology::triangleList;
    CullMode cull = CullMode::none;
    FrontFace frontFace = FrontFace::clockwise;
    // A depth bias (M6.6: the shadow maps'), added to each fragment's depth: `depthBiasConstant` in
    // units of the depth format's smallest step, plus `depthBiasSlope` times the triangle's largest
    // depth slope, the sum kept within `depthBiasClamp` (0: unclamped). Reverse-Z moves a fragment
    // away from the view with negative values. All 0: no bias.
    float depthBiasConstant = 0.0f;
    float depthBiasSlope = 0.0f;
    float depthBiasClamp = 0.0f;
    BlendState blend[kMaxColourTargets];  // one per colour target
    DepthStencilState depthStencil;

    // The formats of the pass this pipeline draws in (Device::swapchainFormat for the swapchain).
    Format colourFormats[kMaxColourTargets] = {};
    uint32_t colourCount = 0;
    Format depthFormat = Format::undefined;

    const char* name = nullptr;  // shown in logs; not part of the pipeline's identity
};

// A compute pipeline (Device::createComputePipeline), made from one entry point of a shader pack
// module. It shares the graphics pipelines' handles, layout and push constants.
struct ComputePipelineDesc
{
    const char* module = nullptr;
    const char* entry = "csMain";
    const char* name = nullptr;  // shown in logs; not part of the pipeline's identity
};

enum class IndexType : uint8_t
{
    uint16,
    uint32,
};

// One indexed draw read by CommandList::drawIndexedIndirect, as a shader writes it: 20 bytes, the
// fields of drawIndexed in Vulkan's order.
struct DrawIndexedArgs
{
    uint32_t indexCount;
    uint32_t instanceCount;
    uint32_t firstIndex;
    int32_t vertexOffset;
    uint32_t firstInstance;
};
static_assert(sizeof(DrawIndexedArgs) == 20, "DrawIndexedArgs is VkDrawIndexedIndirectCommand");

// One draw without indices read by CommandList::drawIndirect, as a shader writes it: 16 bytes, the
// fields of draw in Vulkan's order (M5.2).
struct DrawArgs
{
    uint32_t vertexCount;
    uint32_t instanceCount;
    uint32_t firstVertex;
    uint32_t firstInstance;
};
static_assert(sizeof(DrawArgs) == 16, "DrawArgs is VkDrawIndirectCommand");

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_COMMANDS_H
