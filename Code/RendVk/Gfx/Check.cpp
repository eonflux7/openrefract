// rend-rewrite M1.2, M1.3: the pass and swizzle checks, run once when the device is created
// (Device::create).
//
// M2.4: the pool check allocates and frees ranges of the geometry pool, checking alignment, the
// merging of free ranges, that a range freed while a frame is recorded is reused only after the
// frame, and that an extra empty block is released; then it draws quads whose vertices are pulled
// from the pool, one element of each VertexElement type, and reads the decoded values back.
//
// M4.2: the storage check uploads mip 0 of a storage texture, has a dispatch read it through the
// sampled view and write mip 1 through the storage binding, and reads mip 1 back.
//
// The pass check draws through the public frame and pipeline API into two 16x16 offscreen targets
// and reads the result back, so a broken pass, layout, barrier, stencil, blend, clear or vertex
// format path stops the device at start-up instead of drawing wrongly later. The swizzle check
// samples one-texel textures through the swizzles the D3D9 formats need, and (M3.3) one through its
// sRGB view, blits the result to twice its size and reads that back. Shaders/check.slang.
#include "DeviceImpl.h"

#include <algorithm>
#include <cmath>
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
    uint32_t poolBuffer;  // the pool check's vertices
    uint32_t poolOffset;
    uint32_t poolStride;
    uint32_t pad2;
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

bool Device::Impl::checkSwizzles(Device& owner)
{
    // One texel per texture, read through the swizzle a D3D9 format needs: X8R8G8B8, L8, A8L8, A8
    // and A4R4G4B4 (stored as B4G4R4A4: bits 15-12 alpha, 11-8 red, 7-4 green, 3-0 blue).
    struct Case
    {
        const char* name;
        Format format;
        Swizzle swizzle;
        uint8_t texel[4];
        uint8_t want[4];  // RGBA
        bool srgb;        // sampled through the sRGB view (TextureView::srgb)
    };
    using C = Component;
    const Case cases[] = {
        {"X8R8G8B8", Format::bgra8Unorm, {C::identity, C::identity, C::identity, C::one}, {10, 20, 30, 40}, {30, 20, 10, 255}, false},
        {"L8", Format::r8Unorm, {C::r, C::r, C::r, C::one}, {77}, {77, 77, 77, 255}, false},
        {"A8L8", Format::rg8Unorm, {C::r, C::r, C::r, C::g}, {50, 200}, {50, 50, 50, 200}, false},
        {"A8", Format::r8Unorm, {C::zero, C::zero, C::zero, C::r}, {99}, {0, 0, 0, 99}, false},
        {"A4R4G4B4", Format::b4g4r4a4Unorm, {C::g, C::r, C::a, C::b}, {0x40, 0x8F}, {255, 68, 0, 136}, false},
        // sRGB 55, 128, 188 decode to linear 9.74, 55.04, 128.24 (of 255); alpha is not encoded.
        {"A8R8G8B8 as sRGB", Format::bgra8Unorm, {}, {188, 128, 55, 40}, {10, 55, 128, 40}, true},
    };
    constexpr uint32_t kCases = sizeof(cases) / sizeof(cases[0]);
    constexpr uint32_t kWidth = 8;  // columns past the cases keep the clear colour, transparent black

    Texture textures[kCases];
    TextureDesc td;
    for (uint32_t i = 0; i < kCases; ++i)
    {
        td.format = cases[i].format;
        td.swizzle = cases[i].swizzle;
        td.name = cases[i].name;
        textures[i] = owner.createTexture(td);
        if (textures[i])
            owner.upload(textures[i], 0, 0, cases[i].texel);
    }
    td = TextureDesc();
    td.format = Format::rgba8Unorm;
    td.width = kWidth;
    td.height = 1;
    td.usage = TextureUsage::colorTarget | TextureUsage::copySource;
    td.name = "swizzle check: target";
    const Texture target = owner.createTexture(td);
    td.width = kWidth * 2;
    td.height = 2;
    td.usage = TextureUsage::sampled | TextureUsage::copySource;
    td.name = "swizzle check: blit";
    const Texture scaled = owner.createTexture(td);
    BufferDesc bd;
    bd.size = kWidth * 2 * 2 * 4;
    bd.memory = Memory::readback;
    bd.name = "swizzle check: readback";
    const Buffer readback = owner.createBuffer(bd);
    auto cleanUp = [&] {
        for (Texture t : textures)
            owner.destroy(t);
        owner.destroy(target);
        owner.destroy(scaled);
        owner.destroy(readback);
    };
    bool ok = target && scaled && readback;
    for (uint32_t i = 0; i < kCases; ++i)
        ok = ok && textures[i] && (!cases[i].srgb || owner.descriptor(textures[i], TextureView::srgb) != 0);
    // A format without an sRGB form has no sRGB view.
    if (ok && owner.descriptor(textures[1], TextureView::srgb) != 0)
    {
        logf("swizzle check: an L8 texture has an sRGB view");
        ok = false;
    }
    if (!ok)
    {
        cleanUp();
        return false;
    }

    PipelineDesc pd;
    pd.name = "check: textured";
    pd.module = "check";
    pd.fragmentEntry = "psTextured";
    pd.bindingCount = 1;
    pd.bindings[0].stride = sizeof(CheckVertex);
    pd.attributeCount = 2;
    pd.attributes[0] = {0, 0, VertexFormat::float2, 0};
    pd.attributes[1] = {1, 0, VertexFormat::bgra8Unorm, 8};
    pd.colourCount = 1;
    pd.colourFormats[0] = Format::rgba8Unorm;
    const Pipeline textured = owner.createPipeline(pd);
    CommandList* cmd = owner.beginFrame();
    const TransientAllocation vertices = owner.transient(sizeof(CheckVertex) * 6);
    if (!textured || !cmd || !vertices)
    {
        cleanUp();
        return false;
    }
    quad(static_cast<CheckVertex*>(vertices.data), -1.0f, -1.0f, 1.0f, 1.0f, 0xFFFFFFFFu);
    SamplerDesc sd;
    sd.magFilter = sd.minFilter = Filter::nearest;
    sd.mipFilter = MipFilter::none;
    sd.addressU = sd.addressV = AddressMode::clamp;
    CheckPush push{};
    push.colour[0] = push.colour[1] = push.colour[2] = push.colour[3] = 1.0f;
    push.sampler = owner.sampler(sd);

    PassDesc pass;
    pass.name = "swizzle check";
    pass.colourCount = 1;
    pass.colour[0].texture = target;
    pass.colour[0].load = LoadOp::clear;
    ok = cmd->beginPass(pass);
    cmd->setVertexBuffer(0, vertices.buffer, vertices.offset);
    cmd->setPipeline(textured);
    for (uint32_t i = 0; i < kCases; ++i)
    {
        push.texture = owner.descriptor(textures[i], cases[i].srgb ? TextureView::srgb : TextureView::plain);
        cmd->pushConstants(&push, sizeof(push));
        cmd->setScissor(Rect{int32_t(i), 0, 1, 1});
        cmd->draw(6);
    }
    cmd->endPass();
    BlitRegion from, to;
    from.texture = target;
    from.rect = {0, 0, kWidth, 1};
    to.texture = scaled;
    to.rect = {0, 0, kWidth * 2, 2};
    ok = cmd->blit(from, to, Filter::nearest) && ok;
    ok = cmd->copyToBuffer(scaled, 0, 0, readback) && ok;
    ok = owner.present() && ok;
    owner.waitIdle();

    if (ok)
    {
        const uint8_t* texels = static_cast<const uint8_t*>(owner.mapped(readback));
        static const uint8_t cleared[4] = {0, 0, 0, 0};
        for (uint32_t y = 0; y < 2 && ok; ++y)
            for (uint32_t x = 0; x < kWidth * 2 && ok; ++x)
            {
                const uint32_t column = x / 2;
                const uint8_t* want = column < kCases ? cases[column].want : cleared;
                const uint8_t* got = texels + (y * kWidth * 2 + x) * 4;
                for (int c = 0; c < 4; ++c)
                    if (std::abs(int(got[c]) - int(want[c])) > 1)
                    {
                        logf("swizzle check: %s at %u,%u reads %u,%u,%u,%u; expected %u,%u,%u,%u",
                             column < kCases ? cases[column].name : "the cleared column", x, y, got[0], got[1],
                             got[2], got[3], want[0], want[1], want[2], want[3]);
                        ok = false;
                        break;
                    }
            }
    }
    else
        logf("swizzle check: recording or submitting failed");
    if (ok)
        logf("swizzle check: X8R8G8B8, L8, A8L8, A8 and A4R4G4B4 swizzles, an sRGB view and a scaled blit read back "
             "as expected");
    cleanUp();
    return ok;
}

namespace {

// One pool check case: an element of `type` stored in `bytes`, and the float4 it decodes to.
struct PoolCase
{
    VertexElement type;
    uint32_t bytes[4];
    float want[4];
};

uint32_t pack16(uint32_t low, uint32_t high)
{
    return (low & 0xFFFF) | (high << 16);
}

uint32_t pack10(int32_t x, int32_t y, int32_t z)
{
    return (uint32_t(x) & 0x3FF) | ((uint32_t(y) & 0x3FF) << 10) | ((uint32_t(z) & 0x3FF) << 20);
}

uint32_t floatBits(float f)
{
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

// A pool check vertex (Shaders/check.slang, vsPulled): position, element type, element. 28 bytes,
// so vertices do not start at 16-byte boundaries.
struct PoolVertex
{
    float x, y;
    uint32_t type;
    uint32_t bytes[4];
};
static_assert(sizeof(PoolVertex) == 28, "pool check vertex stride");

} // namespace

bool Device::Impl::checkPool(Device& owner)
{
    // The allocator, on the empty pool the device starts with.
    bool ok = owner.poolStats().blocks == 0;
    const PoolRange a = owner.allocate(100);
    const PoolRange b = owner.allocate(1000, 256);
    const PoolRange c = owner.allocate(64);
    ok = ok && a && b && c && a.size == 100 && a.offset % 16 == 0 && b.offset % 256 == 0 && c.offset % 16 == 0 &&
         a.buffer.index == b.buffer.index && b.buffer.index == c.buffer.index &&
         (a.offset + 112 <= b.offset || b.offset + 1008 <= a.offset) && (b.offset + 1008 <= c.offset || c.offset + 64 <= b.offset) &&
         (a.offset + 112 <= c.offset || c.offset + 64 <= a.offset) && owner.poolStats().ranges == 3;
    owner.free(a);
    owner.free(b);
    owner.free(c);
    owner.waitIdle();
    // The three ranges merged back: the whole block fits at its start.
    const PoolStats empty = owner.poolStats();
    const PoolRange whole = owner.allocate(empty.blockBytes);
    ok = ok && empty.blocks == 1 && empty.ranges == 0 && empty.usedBytes == 0 && whole && whole.offset == 0 &&
         owner.poolStats().blocks == 1;
    owner.free(whole);
    // A range larger than a block gets a block of its own, released when it is freed.
    const PoolRange large = owner.allocate(empty.blockBytes + (1u << 20));
    ok = ok && large && large.offset == 0 && owner.poolStats().blocks == 2;
    owner.free(large);
    owner.waitIdle();
    ok = ok && owner.poolStats().blocks == 1 && owner.poolStats().usedBytes == 0;
    if (!ok)
    {
        logf("pool check: allocation, alignment, merging or block release is wrong");
        return false;
    }

    // Vertex pulling: one quad per element type.
    const PoolCase cases[] = {
        {VertexElement::float1, {floatBits(1.5f)}, {1.5f, 0, 0, 1}},
        {VertexElement::float2, {floatBits(-2.0f), floatBits(3.25f)}, {-2.0f, 3.25f, 0, 1}},
        {VertexElement::float3, {floatBits(1), floatBits(2), floatBits(3)}, {1, 2, 3, 1}},
        {VertexElement::float4, {floatBits(4), floatBits(5), floatBits(6), floatBits(-7)}, {4, 5, 6, -7}},
        {VertexElement::colour, {0x80FF4020u}, {1.0f, 64 / 255.0f, 32 / 255.0f, 128 / 255.0f}},
        {VertexElement::ubyte4, {0xFA030201u}, {1, 2, 3, 250}},
        {VertexElement::short2, {pack16(uint32_t(-3), 1000)}, {-3, 1000, 0, 1}},
        {VertexElement::short4, {pack16(0x8000, 32767), pack16(5, uint32_t(-5))}, {-32768, 32767, 5, -5}},
        {VertexElement::ubyte4n, {0x6633FF00u}, {0, 1, 0.2f, 0.4f}},
        {VertexElement::short2n, {pack16(0x8000, 16384)}, {-1, 16384 / 32767.0f, 0, 1}},
        {VertexElement::short4n, {pack16(32767, uint32_t(-32767)), pack16(0, uint32_t(-100))}, {1, -1, 0, -100 / 32767.0f}},
        {VertexElement::ushort2n, {pack16(65535, 0)}, {1, 0, 0, 1}},
        {VertexElement::ushort4n, {pack16(1, 65535), pack16(32768, 0)}, {1 / 65535.0f, 1, 32768 / 65535.0f, 0}},
        {VertexElement::udec3, {pack10(1023, 5, 512)}, {1023, 5, 512, 1}},
        {VertexElement::dec3n, {pack10(-512, 511, -1)}, {-1, 1, -1 / 511.0f, 1}},
        {VertexElement::half2, {pack16(0x3C00, 0xC000)}, {1, -2, 0, 1}},
        {VertexElement::half4, {pack16(0x3800, 0x7BFF), pack16(0x0000, 0xBC00)}, {0.5f, 65504, 0, -1}},
        {VertexElement::unused, {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu}, {0, 0, 0, 1}},
    };
    constexpr uint32_t kCases = sizeof(cases) / sizeof(cases[0]);

    PoolVertex vertices[kCases * 4];
    for (uint32_t i = 0; i < kCases; ++i)
    {
        const float x0 = -1.0f + 2.0f * i / kCases;
        const float x1 = -1.0f + 2.0f * (i + 1) / kCases;
        const float corners[4][2] = {{x0, -1.0f}, {x1, -1.0f}, {x0, 1.0f}, {x1, 1.0f}};
        for (uint32_t k = 0; k < 4; ++k)
        {
            PoolVertex& v = vertices[i * 4 + k];
            v.x = corners[k][0];
            v.y = corners[k][1];
            v.type = static_cast<uint32_t>(cases[i].type);
            std::memcpy(v.bytes, cases[i].bytes, sizeof(v.bytes));
        }
    }
    // Three indices that are never drawn, then one quad; each case draws from index 3 with its own
    // vertex offset.
    const uint16_t indices[9] = {0xFFFF, 0xFFFF, 0xFFFF, 0, 1, 2, 2, 1, 3};

    const PoolRange spacer = owner.allocate(48);  // so the vertices do not start at offset 0
    const PoolRange vertexRange = owner.allocate(sizeof(vertices));
    const PoolRange indexRange = owner.allocate(sizeof(indices));
    TextureDesc td;
    td.format = Format::rgba32Float;
    td.width = kCases;
    td.height = 1;
    td.usage = TextureUsage::colorTarget | TextureUsage::copySource;
    td.name = "pool check: target";
    const Texture target = owner.createTexture(td);
    BufferDesc bd;
    bd.size = kCases * 16;
    bd.memory = Memory::readback;
    bd.name = "pool check: readback";
    const Buffer readback = owner.createBuffer(bd);
    PipelineDesc pd;
    pd.name = "check: pulled";
    pd.module = "check";
    pd.vertexEntry = "vsPulled";
    pd.fragmentEntry = "psPulled";
    pd.colourCount = 1;
    pd.colourFormats[0] = Format::rgba32Float;
    const Pipeline pulled = owner.createPipeline(pd);
    auto cleanUp = [&] {
        owner.free(spacer);
        owner.free(vertexRange);
        owner.free(indexRange);
        owner.destroy(target);
        owner.destroy(readback);
    };
    ok = spacer && vertexRange && indexRange && target && readback && pulled &&
         owner.upload(vertexRange, 0, vertices, sizeof(vertices)) && owner.upload(indexRange, 0, indices, sizeof(indices));
    CommandList* cmd = ok ? owner.beginFrame() : nullptr;
    if (!cmd)
    {
        logf("pool check: resources could not be made");
        cleanUp();
        return false;
    }

    CheckPush push{};
    push.poolBuffer = vertexRange.descriptor;
    push.poolOffset = static_cast<uint32_t>(vertexRange.offset);
    push.poolStride = sizeof(PoolVertex);
    PassDesc pass;
    pass.name = "pool check";
    pass.colourCount = 1;
    pass.colour[0].texture = target;
    pass.colour[0].load = LoadOp::clear;
    ok = cmd->beginPass(pass);
    cmd->setPipeline(pulled);
    cmd->pushConstants(&push, sizeof(push));
    cmd->setIndexBuffer(indexRange.buffer, indexRange.offset, IndexType::uint16);
    for (uint32_t i = 0; i < kCases; ++i)
        cmd->drawIndexed(6, 1, 3, static_cast<int32_t>(i * 4));
    cmd->endPass();
    ok = cmd->copyToBuffer(target, 0, 0, readback) && ok;

    // Freed while the frame that reads them is recorded: still held until it has run.
    const uint64_t used = owner.poolStats().usedBytes;
    owner.free(spacer);
    owner.free(vertexRange);
    owner.free(indexRange);
    const bool held = owner.poolStats().usedBytes == used && owner.poolStats().ranges == 0;
    ok = owner.present() && ok;
    owner.waitIdle();
    if (!held || owner.poolStats().usedBytes != 0)
    {
        logf("pool check: ranges freed during a frame were %s", held ? "not returned after it" : "returned before it ran");
        ok = false;
    }

    if (ok)
    {
        const float* texels = static_cast<const float*>(owner.mapped(readback));
        for (uint32_t i = 0; i < kCases && ok; ++i)
            for (int k = 0; k < 4; ++k)
            {
                const float want = cases[i].want[k];
                const float got = texels[i * 4 + k];
                if (std::fabs(got - want) > 1e-5f * std::max(1.0f, std::fabs(want)))
                {
                    logf("pool check: element type %u reads %g,%g,%g,%g; expected %g,%g,%g,%g",
                         static_cast<uint32_t>(cases[i].type), texels[i * 4], texels[i * 4 + 1], texels[i * 4 + 2],
                         texels[i * 4 + 3], cases[i].want[0], cases[i].want[1], cases[i].want[2], cases[i].want[3]);
                    ok = false;
                    break;
                }
            }
    }
    else
        logf("pool check: recording or submitting failed");
    if (ok)
        logf("pool check: allocation, merging, deferred reuse, block release and vertex pulling of %u element "
             "types read back as expected",
             kCases);
    owner.destroy(target);
    owner.destroy(readback);
    poolPeakBytes = poolUsedBytes;  // the statistics count the renderer's geometry, not the check's
    return ok;
}

namespace {

float halfToFloat(uint16_t h)
{
    const uint32_t exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
    const float sign = (h & 0x8000) ? -1.0f : 1.0f;
    if (exponent == 0)
        return sign * std::ldexp(static_cast<float>(mantissa), -24);
    if (exponent == 31)
        return sign * INFINITY;
    return sign * std::ldexp(static_cast<float>(mantissa | 0x400), static_cast<int>(exponent) - 25);
}

uint16_t floatToHalf(float f)  // exact for the small integers and halves the check uses
{
    if (f == 0.0f)
        return 0;
    int exponent;
    const float m = std::frexp(f, &exponent);  // f = m * 2^exponent, m in [0.5, 1)
    return static_cast<uint16_t>(((exponent + 14) << 10) | (static_cast<uint32_t>(m * 2048.0f) & 0x3FF));
}

} // namespace

bool Device::Impl::checkStorage(Device& owner)
{
    constexpr uint32_t kTexels = 8;
    TextureDesc td;
    td.format = Format::rg16Float;
    td.width = td.height = kTexels;
    td.mipLevels = 2;
    td.usage = TextureUsage::sampled | TextureUsage::storage | TextureUsage::copySource;
    td.name = "storage check";
    const Texture texture = owner.createTexture(td);
    BufferDesc bd;
    bd.size = (kTexels / 2) * (kTexels / 2) * 4;
    bd.memory = Memory::readback;
    bd.name = "storage check: readback";
    const Buffer readback = owner.createBuffer(bd);
    ComputePipelineDesc pd;
    pd.name = "check: storage";
    pd.module = "check";
    pd.entry = "csStorage";
    const Pipeline pipeline = owner.createComputePipeline(pd);
    uint16_t mip0[kTexels * kTexels * 2];
    for (uint32_t y = 0; y < kTexels; ++y)
        for (uint32_t x = 0; x < kTexels; ++x)
        {
            mip0[(y * kTexels + x) * 2] = floatToHalf(static_cast<float>(x));
            mip0[(y * kTexels + x) * 2 + 1] = floatToHalf(static_cast<float>(y));
        }
    bool ok = texture && readback && pipeline && owner.storageDescriptor(texture, 1) != 0 &&
              owner.upload(texture, 0, 0, mip0);
    CommandList* cmd = ok ? owner.beginFrame() : nullptr;
    if (cmd)
    {
        CheckPush push{};
        push.texture = owner.descriptor(texture);
        push.sampler = owner.storageDescriptor(texture, 1);
        cmd->dispatch(pipeline, &push, sizeof(push), 1, 1);
        ok = cmd->copyToBuffer(texture, 1, 0, readback);
        ok = owner.present() && ok;
        owner.waitIdle();
    }
    else
        ok = false;
    if (ok)
    {
        const uint16_t* got = static_cast<const uint16_t*>(owner.mapped(readback));
        for (uint32_t y = 0; y < kTexels / 2 && ok; ++y)
            for (uint32_t x = 0; x < kTexels / 2 && ok; ++x)
            {
                const float gx = halfToFloat(got[(y * kTexels / 2 + x) * 2]);
                const float gy = halfToFloat(got[(y * kTexels / 2 + x) * 2 + 1]);
                if (gx != 2.0f * x + 1.0f || gy != 2.0f * y + 0.5f)
                {
                    logf("storage check: texel %u,%u of mip 1 reads %g,%g; expected %g,%g", x, y, gx, gy,
                         2.0f * x + 1.0f, 2.0f * y + 0.5f);
                    ok = false;
                }
            }
    }
    else
        logf("storage check: resources could not be made, or recording or submitting failed");
    if (ok)
        logf("storage check: a dispatch read an uploaded mip through the sampled view and wrote the next "
             "through the storage binding as expected");
    owner.destroy(texture);
    owner.destroy(readback);
    return ok;
}

} // namespace gfx
} // namespace rendvk
