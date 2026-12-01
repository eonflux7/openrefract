// rend-rewrite M2.5: the renderer's textures on the GPU (Texture.h). Built into the renderer image,
// where EngineTexture and the texture manager live.
#include "Texture.h"
#include "Formats.h"
#include "../D3D9Off/Bridge.h"
#include "../Gfx/Device.h"

#include "../../BF2/RendDX9/Texture.h"
#include "../../BF2/RendDX9/ResourceTracker.h"
#include "../../RendDX9Abi/BfMemory.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace dice {
namespace hfe {
namespace dx9rend {

const std::string& textureManagerOriginLabel();   // TextureManager.cpp, TM+0x9C

void textureReleaseGpu(EngineTexture* tex)
{
    if (!tex->gpuTexture)
        return;
    if (::rendvk::gfx::Device* device = ::rendvk::bridge::device())
        device->destroy(tex->gpuTexture);
    tex->gpuTexture = ::rendvk::gfx::Texture();
}

TextureLockRecord* textureLockGpu(EngineTexture* tex, TextureLockRecord* rec)
{
    namespace gfx = ::rendvk::gfx;
    ++tex->lockCount;
    rec->staging = 0;
    rec->pBits = 0;
    gfx::Format format;
    gfx::Swizzle swizzle;
    gfx::Device* const device = ::rendvk::bridge::device();
    if (!device || !::rendvk::texture::loadFormat(tex->format, format, swizzle))
    {
        std::fprintf(stderr, "[rend-vk] texture lock of %s: no device or format\n", tex->name.c_str());
        std::fflush(stderr);
        return rec;
    }
    const uint64_t bytes = ::rendvk::texture::mipBytes(format, rec->width, rec->height, rec->depth);
    void* const level = ::operator new(static_cast<size_t>(bytes));
    std::memset(level, 0, static_cast<size_t>(bytes));
    rec->pBits = level;

    gfx::BufferDesc bd;
    bd.size = bytes;
    bd.memory = gfx::Memory::readback;
    bd.name = "texture lock readback";
    const gfx::Buffer readback = device->createBuffer(bd);
    const uint32_t layer = rec->face == 0x7FFFFFFF ? 0 : rec->face;
    ::rendvk::bridge::endPass();
    gfx::CommandList* const cmd = device->beginFrame();
    // A format the load expanded (texture::expandsTo8) is packed back into the D3D9 format the
    // caller reads: two bytes a texel, in the first half of the level.
    const bool expanded = ::rendvk::texture::expandsTo8(tex->format);
    if (readback && cmd && cmd->copyToBuffer(tex->gpuTexture, rec->mip, layer, readback) && device->finish())
    {
        if (expanded)
            ::rendvk::texture::pack16(tex->format, device->mapped(readback),
                                      static_cast<size_t>(bytes / 4u), level);
        else
            std::memcpy(level, device->mapped(readback), static_cast<size_t>(bytes));
    }
    else
    {
        std::fprintf(stderr, "[rend-vk] texture lock of %s: the readback failed\n", tex->name.c_str());
        std::fflush(stderr);
    }
    if (readback)
        device->destroy(readback);
    static unsigned int locks = 0;
    if (++locks <= 8)
    {
        std::fprintf(stderr, "[rend-vk] texture lock %u: %s mip %u read back from the GPU (%llu bytes)\n",
                     locks, tex->name.c_str(), rec->mip, static_cast<unsigned long long>(bytes));
        std::fflush(stderr);
    }
    return rec;
}

bool textureUnlockGpu(EngineTexture* tex, TextureLockRecord* rec)
{
    if (rec->pBits)
    {
        if (::rendvk::gfx::Device* const device = ::rendvk::bridge::device())
        {
            const uint32_t layer = rec->face == 0x7FFFFFFF ? 0 : rec->face;
            if (::rendvk::texture::expandsTo8(tex->format))
            {
                // The caller wrote the 16-bit texels textureLockGpu packed; widen them again.
                const size_t texels = static_cast<size_t>(rec->width ? rec->width : 1) *
                                      (rec->height ? rec->height : 1) * (rec->depth ? rec->depth : 1);
                std::vector<unsigned char> wide(texels * 4u);
                ::rendvk::texture::expand16(tex->format, rec->pBits, texels, wide.data());
                device->upload(tex->gpuTexture, rec->mip, layer, wide.data());
            }
            else
                device->upload(tex->gpuTexture, rec->mip, layer, rec->pBits);
        }
        ::operator delete(rec->pBits);
    }
    ::renddx9abi::engineFree(rec);
    --tex->lockCount;
    return true;
}

namespace {

// The texture each effect texture parameter was last given (M6.3), by (D3DX effect, handle).
typedef std::map<std::pair<const void*, const void*>, const EngineTexture*> EffectTextures;

EffectTextures& effectTextures()
{
    static EffectTextures map;
    return map;
}

} // namespace

void textureSetEffectParameter(const void* effect, const void* parameter, const EngineTexture* tex)
{
    if (tex)
        effectTextures()[std::make_pair(effect, parameter)] = tex;
    else
        effectTextures().erase(std::make_pair(effect, parameter));
}

void textureForgetEffectParameters(const EngineTexture* tex)
{
    EffectTextures& map = effectTextures();
    for (EffectTextures::iterator it = map.begin(); it != map.end();)
        it = it->second == tex ? map.erase(it) : std::next(it);
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace texture {

namespace dx9rend = ::dice::hfe::dx9rend;

namespace {
uint32_t g_images = 0;  // attach calls (images)
}

namespace {

uint32_t read32(const unsigned char* p)
{
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
           static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

// DDS_HEADER flags and caps, DDS_PIXELFORMAT flags.
constexpr uint32_t kMagic = 0x20534444u;  // "DDS "
constexpr uint32_t kFlagMipCount = 0x20000u;
constexpr uint32_t kCaps2Cube = 0x200u;
constexpr uint32_t kCaps2CubeAllFaces = 0xFC00u;
constexpr uint32_t kCaps2Volume = 0x200000u;
constexpr uint32_t kPfAlphaPixels = 0x1u;
constexpr uint32_t kPfAlpha = 0x2u;
constexpr uint32_t kPfFourCC = 0x4u;
constexpr uint32_t kPfRgb = 0x40u;
constexpr uint32_t kPfLuminance = 0x20000u;
constexpr uint32_t kFourCCDX10 = 0x30315844u;  // "DX10"

// The D3DFORMAT of an uncompressed pixel layout, 0 for one D3D9 has no format for here.
uint32_t layoutFormat(uint32_t flags, uint32_t bits, uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    if (!(flags & kPfAlphaPixels))
        a = 0;
    if (flags & kPfRgb)
    {
        if (bits == 32)
        {
            if (r == 0xFF0000u && g == 0xFF00u && b == 0xFFu)
                return a == 0xFF000000u ? d3dA8R8G8B8 : d3dX8R8G8B8;
            if (r == 0xFFu && g == 0xFF00u && b == 0xFF0000u)
                return a == 0xFF000000u ? d3dA8B8G8R8 : d3dX8B8G8R8;
            if (r == 0x3FFu && g == 0xFFC00u && b == 0x3FF00000u)
                return d3dA2B10G10R10;
            if (r == 0xFFFFu && g == 0xFFFF0000u && b == 0)
                return d3dG16R16;
        }
        if (bits == 24 && r == 0xFF0000u && g == 0xFF00u && b == 0xFFu)
            return d3dR8G8B8;
        if (bits == 16)
        {
            if (r == 0xF800u && g == 0x7E0u && b == 0x1Fu)
                return d3dR5G6B5;
            if (r == 0x7C00u && g == 0x3E0u && b == 0x1Fu)
                return a == 0x8000u ? d3dA1R5G5B5 : d3dX1R5G5B5;
            if (r == 0xF00u && g == 0xF0u && b == 0xFu)
                return a == 0xF000u ? d3dA4R4G4B4 : d3dX4R4G4B4;
        }
        return 0;
    }
    if (flags & kPfLuminance)
    {
        if (bits == 8)
            return d3dL8;
        if (bits == 16)
            return a == 0xFF00u ? d3dA8L8 : d3dL16;
        return 0;
    }
    if ((flags & kPfAlpha) && bits == 8)
        return d3dA8;
    return 0;
}

} // namespace

const dx9rend::EngineTexture* effectTexture(const void* effect, const void* parameter)
{
    const dx9rend::EffectTextures& map = dx9rend::effectTextures();
    const dx9rend::EffectTextures::const_iterator it = map.find(std::make_pair(effect, parameter));
    return it == map.end() ? nullptr : it->second;
}

gfx::Texture of(const dx9rend::EngineTexture* tex)
{
    if (!tex)
        return gfx::Texture();
    if (tex->gpuTexture)
        return tex->gpuTexture;
    return bridge::texture(tex->baseTexture);
}

bool readDdsHeader(const void* data, size_t size, DdsInfo& out, const char*& why)
{
    const unsigned char* const p = static_cast<const unsigned char*>(data);
    if (size < 128 || read32(p) != kMagic || read32(p + 4) != 124)
    {
        why = "not a DDS file";
        return false;
    }
    const uint32_t flags = read32(p + 8);
    out.height = read32(p + 12);
    out.width = read32(p + 16);
    const uint32_t depth = read32(p + 24);
    const uint32_t mips = read32(p + 28);
    const uint32_t pfFlags = read32(p + 80);
    const uint32_t fourCC = read32(p + 84);
    const uint32_t caps2 = read32(p + 112);

    out.mipLevels = (flags & kFlagMipCount) && mips ? mips : 1;
    out.depth = 1;
    if (caps2 & kCaps2Volume)
    {
        out.resourceType = 4;
        out.depth = depth ? depth : 1;
    }
    else if (caps2 & kCaps2Cube)
    {
        if ((caps2 & kCaps2CubeAllFaces) != kCaps2CubeAllFaces)
        {
            why = "a cube map without all six faces";
            return false;
        }
        out.resourceType = 5;
    }
    else
    {
        out.resourceType = 3;
    }

    if (pfFlags & kPfFourCC)
    {
        if (fourCC == kFourCCDX10)
        {
            why = "a DDS file with a DX10 header";
            return false;
        }
        out.format = fourCC;
    }
    else
    {
        out.format = layoutFormat(pfFlags, read32(p + 88), read32(p + 92), read32(p + 96),
                                  read32(p + 100), read32(p + 104));
        if (!out.format)
        {
            why = "a pixel layout with no D3D9 format";
            return false;
        }
    }
    if (!out.width || !out.height)
    {
        why = "a DDS file of zero size";
        return false;
    }
    return true;
}

uint64_t mipBytes(gfx::Format format, uint32_t width, uint32_t height, uint32_t depth)
{
    const gfx::FormatInfo* fi = gfx::formatInfo(format);
    if (!fi)
        return 0;
    const uint64_t blocksWide = (std::max(width, 1u) + fi->blockWidth - 1) / fi->blockWidth;
    const uint64_t blocksHigh = (std::max(height, 1u) + fi->blockHeight - 1) / fi->blockHeight;
    return blocksWide * blocksHigh * std::max(depth, 1u) * fi->blockBytes;
}

void attach(dx9rend::EngineTexture* tex, gfx::Texture gpu, const unsigned int desc[7])
{
    if (tex->baseTexture)
    {
        dx9rend::resourceTrackerRemove(0, tex->baseTexture);
        tex->baseTexture->Release();
        tex->baseTexture = 0;
    }
    ++g_images;  // holders of texture indices refresh (images)
    dx9rend::textureReleaseGpu(tex);
    tex->lockCount = 0;
    tex->gpuTexture = gpu;

    std::memcpy(&tex->width, desc, 0x1C);
    tex->name = dx9rend::textureManagerOriginLabel();

    // The texture's bytes as textureAttach counts them for a D3D9 texture.
    int w = static_cast<int>(tex->width), h = static_cast<int>(tex->height),
        d = static_cast<int>(tex->depth);
    const int bpp = dx9rend::bitsPerPixel(tex->format);
    tex->totalBytes = 0;
    for (unsigned int i = 0; i < tex->mipLevels; ++i)
    {
        tex->totalBytes += static_cast<unsigned int>(h * w * d * bpp / 8);
        h >>= 1;
        w >>= 1;
        if (d > 1)
            d >>= 1;
    }
}

uint32_t images()
{
    return g_images;
}

namespace {
uint32_t g_loads = 0;
uint64_t g_loadBytes = 0;
double g_loadSeconds = 0.0;
}

void countLoad(uint64_t bytes, double seconds)
{
    ++g_loads;
    g_loadBytes += bytes;
    g_loadSeconds += seconds;
}

void loadTotals(uint32_t& count, uint64_t& bytes, double& seconds)
{
    count = g_loads;
    bytes = g_loadBytes;
    seconds = g_loadSeconds;
}

void logSkipped(const char* path, const char* why)
{
    static std::set<std::string> logged;
    std::string key(path ? path : "(null)");
    key += '\n';
    key += why;
    if (!logged.insert(key).second)
        return;
    std::fprintf(stderr, "[rend-vk] texture %s not loaded: %s\n", path ? path : "(null)", why);
    std::fflush(stderr);
}

void logStandIn(const char* name)
{
    static std::set<std::string> logged;
    if (!logged.insert(name ? name : "(null)").second)
        return;
    std::fprintf(stderr, "[rend-vk] texture %s: system-memory pool, loaded as a D3D9 stand-in texture\n",
                 name ? name : "(null)");
    std::fflush(stderr);
}

} // namespace texture
} // namespace rendvk
