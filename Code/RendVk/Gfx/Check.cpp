// rend-rewrite M1.2: the pass check, run once when the device is created (Device::create).
//
// Draws through the public frame and pipeline API into two 16x16 offscreen targets and reads the
// result back, so a broken pass, layout, barrier, stencil, blend, clear or vertex format path
// stops the device at start-up instead of drawing wrongly later. Shaders/check.slang.
#include "DeviceImpl.h"

#include <cstdlib>
#include <cstring>

namespace rendvk {
namespace gfx {

namespace {

constexpr uint32_t kSize = 16;

// Shaders/check.slang, Push.
struct CheckPush
{
    float colour[4];
    uint32_t texture;
    uint32_t sampler;
    uint32_t pad[2];
};

struct CheckVertex
{
    float x, y;
    uint32_t colour;  // D3DCOLOR: 0xAARRGGBB, bytes B, G, R, A in memory
};
static_assert(sizeof(CheckVertex) == 12, "vertex stride");

// Two triangles covering x0..x1, y0..y1 in normalised device coordinates.
void quad(CheckVertex* v, float x0, float y0, float x1, float y1, uint32_t colour)
{
    const CheckVertex corners[6] = {{x0, y0, colour}, {x1, y0, colour}, {x0, y1, colour},
                                    {x1, y0, colour}, {x1, y1, colour}, {x0, y1, colour}};
    std::memcpy(v, corners, sizeof(corners));
}

// The expected texel of the second target at x, y (RGBA bytes).
void expected(uint32_t x, uint32_t y, uint8_t out[4])
{
    static const uint8_t red[4] = {255, 0, 0, 255};
    static const uint8_t blue[4] = {0, 0, 255, 255};
    static const uint8_t green[4] = {0, 255, 0, 255};
    static const uint8_t blended[4] = {128, 128, 255, 255};  // white at alpha 128/255 over blue
    const uint8_t* c = y >= 12 ? green : x < 8 ? red : blue;
    if (x >= 12 && y < 4)
        c = blended;
    std::memcpy(out, c, 4);
}

} // namespace

bool Device::Impl::checkPasses(Device& owner)
{
    const Format depthFormat = owner.supports(Format::d24UnormS8, TextureUsage::depthTarget) ? Format::d24UnormS8
                                                                                             : Format::d32FloatS8;
    TextureDesc td;
    td.format = Format::rgba8Unorm;
    td.width = td.height = kSize;
    td.usage = TextureUsage::colorTarget | TextureUsage::sampled;
    td.name = "pass check: masked target";
    const Texture masked = owner.createTexture(td);
    td.usage = TextureUsage::colorTarget | TextureUsage::copySource;
    td.name = "pass check: result";
    const Texture result = owner.createTexture(td);
    td.format = depthFormat;
    td.usage = TextureUsage::depthTarget;
    td.name = "pass check: depth and stencil";
    const Texture depth = owner.createTexture(td);
    BufferDesc bd;
    bd.size = kSize * kSize * 4;
    bd.memory = Memory::readback;
    bd.name = "pass check: readback";
    const Buffer readback = owner.createBuffer(bd);
    auto cleanUp = [&] {
        owner.destroy(masked);
        owner.destroy(result);
        owner.destroy(depth);
        owner.destroy(readback);
    };
    if (!masked || !result || !depth || !readback)
    {
        cleanUp();
        return false;
    }

    PipelineDesc pd;
    pd.module = "check";
    pd.fragmentEntry = "psSolid";
    pd.bindingCount = 1;
    pd.bindings[0].stride = sizeof(CheckVertex);
    pd.attributeCount = 2;
    pd.attributes[0] = {0, 0, VertexFormat::float2, 0};
    pd.attributes[1] = {1, 0, VertexFormat::bgra8Unorm, 8};
    pd.colourCount = 1;
    pd.colourFormats[0] = Format::rgba8Unorm;
    pd.depthFormat = depthFormat;
    pd.depthStencil.stencilTest = true;

    PipelineDesc maskDesc = pd;  // writes the stencil only
    maskDesc.name = "check: mask";
    maskDesc.blend[0].writeMask = 0;
    maskDesc.depthStencil.front.pass = maskDesc.depthStencil.back.pass = StencilOp::replace;
    PipelineDesc insideDesc = pd;  // draws where the stencil equals the reference
    insideDesc.name = "check: inside";
    insideDesc.depthStencil.front.compare = insideDesc.depthStencil.back.compare = CompareOp::equal;
    PipelineDesc texturedDesc = pd;
    texturedDesc.name = "check: textured";
    texturedDesc.fragmentEntry = "psTextured";
    texturedDesc.depthFormat = Format::undefined;
    texturedDesc.depthStencil = DepthStencilState();
    PipelineDesc blendDesc = texturedDesc;
    blendDesc.name = "check: blend";
    blendDesc.fragmentEntry = "psSolid";
    blendDesc.blend[0].enable = true;
    blendDesc.blend[0].srcColour = BlendFactor::srcAlpha;
    blendDesc.blend[0].dstColour = BlendFactor::invSrcAlpha;
    blendDesc.blend[0].dstAlpha = BlendFactor::invSrcAlpha;  // alpha: 128 + 255 * 127/255
    const Pipeline mask = owner.createPipeline(maskDesc);
    const Pipeline inside = owner.createPipeline(insideDesc);
    const Pipeline textured = owner.createPipeline(texturedDesc);
    const Pipeline blend = owner.createPipeline(blendDesc);
    if (!mask || !inside || !textured || !blend || owner.createPipeline(insideDesc).index != inside.index)
    {
        logf("pass check: pipelines could not be made, or the cache returned a different one");
        cleanUp();
        return false;
    }

    CommandList* cmd = owner.beginFrame();
    const TransientAllocation vertices = owner.transient(sizeof(CheckVertex) * 24);
    if (!cmd || !vertices)
    {
        cleanUp();
        return false;
    }
    CheckVertex* v = static_cast<CheckVertex*>(vertices.data);
    quad(v + 0, -1.0f, -1.0f, 0.0f, 1.0f, 0xFFFFFFFFu);   // the mask: left half
    quad(v + 6, -1.0f, -1.0f, 1.0f, 1.0f, 0xFFFF0000u);   // red, inside the mask
    quad(v + 12, -1.0f, -1.0f, 1.0f, 1.0f, 0xFFFFFFFFu);  // the sampled target, unchanged
    quad(v + 18, -1.0f, -1.0f, 1.0f, 1.0f, 0x80FFFFFFu);  // white at alpha 128, scissored

    CheckPush push{};
    push.colour[0] = push.colour[1] = push.colour[2] = push.colour[3] = 1.0f;
    SamplerDesc sd;
    sd.magFilter = sd.minFilter = Filter::nearest;
    sd.mipFilter = MipFilter::none;
    sd.addressU = sd.addressV = AddressMode::clamp;
    push.sampler = owner.sampler(sd);
    push.texture = owner.descriptor(masked);

    // Pass 1: blue, a stencil mask over the left half, red inside it, then green over the bottom
    // four rows by an in-pass clear.
    PassDesc pass;
    pass.name = "pass check: masked";
    pass.colourCount = 1;
    pass.colour[0].texture = masked;
    pass.colour[0].load = LoadOp::clear;
    pass.colour[0].clear = {0.0f, 0.0f, 1.0f, 1.0f};
    pass.depth.texture = depth;
    pass.depth.depthLoad = LoadOp::clear;
    pass.depth.stencilLoad = LoadOp::clear;
    bool ok = cmd->beginPass(pass);
    cmd->setVertexBuffer(0, vertices.buffer, vertices.offset);
    cmd->pushConstants(&push, sizeof(push));
    cmd->setPipeline(mask);
    cmd->setStencil(1);
    cmd->draw(6, 1, 0);
    cmd->setPipeline(inside);
    cmd->draw(6, 1, 6);
    ClearValues green;
    green.colour = true;
    green.colourValue = {0.0f, 1.0f, 0.0f, 1.0f};
    const Rect bottom{0, 12, kSize, 4};
    cmd->clear(green, &bottom, 1);
    cmd->endPass();

    // Pass 2: the first target sampled into the second, then half-transparent white blended over
    // the top-right corner through the scissor.
    PassDesc second;
    second.name = "pass check: result";
    second.colourCount = 1;
    second.colour[0].texture = result;
    second.colour[0].load = LoadOp::clear;
    ok = cmd->beginPass(second) && ok;
    cmd->setVertexBuffer(0, vertices.buffer, vertices.offset);
    cmd->setPipeline(textured);
    cmd->draw(6, 1, 12);
    cmd->setPipeline(blend);
    cmd->setScissor(Rect{12, 0, 4, 4});
    cmd->draw(6, 1, 18);
    cmd->endPass();
    ok = cmd->copyToBuffer(result, 0, 0, readback) && ok;
    ok = owner.present() && ok;
    owner.waitIdle();

    if (ok)
    {
        const uint8_t* texels = static_cast<const uint8_t*>(owner.mapped(readback));
        for (uint32_t y = 0; y < kSize && ok; ++y)
            for (uint32_t x = 0; x < kSize && ok; ++x)
            {
                uint8_t want[4];
                expected(x, y, want);
                const uint8_t* got = texels + (y * kSize + x) * 4;
                for (int c = 0; c < 4; ++c)
                    if (std::abs(int(got[c]) - int(want[c])) > 2)
                    {
                        logf("pass check: texel %u,%u is %u,%u,%u,%u; expected %u,%u,%u,%u", x, y, got[0], got[1],
                             got[2], got[3], want[0], want[1], want[2], want[3]);
                        ok = false;
                        break;
                    }
            }
    }
    else
        logf("pass check: recording or submitting failed");
    if (ok)
        logf("pass check: stencil mask, in-pass clear, scissored blend and sampled target read back as "
             "expected (depth format %s)",
             depthFormat == Format::d24UnormS8 ? "D24S8" : "D32FS8");
    cleanUp();
    return ok;
}

} // namespace gfx
} // namespace rendvk
