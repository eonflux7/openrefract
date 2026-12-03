// rend-rewrite M2.5: the renderer's textures on the GPU (Texture.h). Built into the renderer image,
// where EngineTexture and the texture manager live.
#include "Texture.h"
#include "Formats.h"
#include "../Gfx/Device.h"
#include "../Screen/Screen.h"

#include "../../BF2/RendDX9/Texture.h"
#include "../../BF2/RendDX9/ResourceTracker.h"
#include "../../RendDX9Abi/BfMemory.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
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

void textureReleaseImage(EngineTexture* tex)
{
    std::vector<unsigned char>().swap(tex->cpuImage);
    if (!tex->gpuTexture)
        return;
    if (::rendvk::gfx::Device* device = ::rendvk::device())
        device->destroy(tex->gpuTexture);
    tex->gpuTexture = ::rendvk::gfx::Texture();
}

TextureLockRecord* textureLockImage(EngineTexture* tex, TextureLockRecord* rec)
{
    namespace gfx = ::rendvk::gfx;
    ++tex->lockCount;
    rec->staging = 0;
    rec->pBits = 0;
    if (!tex->cpuImage.empty())
    {
        // A system-memory texture locks in place, as D3D9 locks one.
        const uint64_t offset = ::rendvk::texture::cpuLevelOffset(tex, rec->mip, rec->face);
        if (offset == ~0ull)
        {
            std::fprintf(stderr, "[rend-vk] texture lock of %s: no mip %u face %u\n", tex->name.c_str(),
                         rec->mip, rec->face);
            std::fflush(stderr);
            return rec;
        }
        rec->pBits = tex->cpuImage.data() + offset;
        return rec;
    }
    gfx::Format format;
    gfx::Swizzle swizzle;
    gfx::Device* const device = ::rendvk::device();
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
    ::rendvk::screen::endPass();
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

void textureWithoutImage(const char* what, const EngineTexture* tex)
{
    std::fprintf(stderr, "[rend-vk] texture %s of '%s': it has no image, and the Vulkan build has no D3D9 "
                         "texture; stopping\n", what, tex->name.c_str());
    std::fflush(stderr);
    std::abort();
}

bool textureUnlockImage(EngineTexture* tex, TextureLockRecord* rec)
{
    if (rec->pBits && tex->cpuImage.empty())
    {
        if (::rendvk::gfx::Device* const device = ::rendvk::device())
        {
            const uint32_t layer = rec->face == 0x7FFFFFFF ? 0 : rec->face;
            if (::rendvk::texture::expandsTo8(tex->format))
            {
                // The caller wrote the 16-bit texels textureLockImage packed; widen them again.
                const size_t texels = static_cast<size_t>(rec->width ? rec->width : 1) *
                                      (rec->height ? rec->height : 1) * (rec->depth ? rec->depth : 1);
                std::vector<unsigned char> wide(texels * 4u);
                ::rendvk::texture::expand16(tex->format, rec->pBits, texels, wide.data());
                device->upload(tex->gpuTexture, rec->mip, layer, wide.data());
                ::rendvk::texture::countUpload(::rendvk::texture::Upload::lock, wide.size());
            }
            else
            {
                device->upload(tex->gpuTexture, rec->mip, layer, rec->pBits);
                ::rendvk::texture::countUpload(::rendvk::texture::Upload::lock,
                                               ::rendvk::texture::cpuLevelBytes(tex->format, rec->width,
                                                                                rec->height, rec->depth));
            }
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
uint64_t g_uploadCount[4] = {};
uint64_t g_uploadBytes[4] = {};
}

void countUpload(Upload kind, uint64_t bytes)
{
    ++g_uploadCount[static_cast<int>(kind)];
    g_uploadBytes[static_cast<int>(kind)] += bytes;
}

void logUploads()
{
    static const char* const names[4] = {"new images", "copied regions", "movie frames", "unlocked levels"};
    std::fprintf(stderr, "[rend-vk] code-made textures uploaded:");
    for (int i = 0; i < 4; ++i)
        std::fprintf(stderr, "%s %llu %s, %.1f MB", i ? ";" : "", static_cast<unsigned long long>(g_uploadCount[i]),
                     names[i], static_cast<double>(g_uploadBytes[i]) / (1024.0 * 1024.0));
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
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
    return tex->gpuTexture;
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

namespace {

// Writes the created description into `tex` as textureAttach does for a D3D9 texture: the name
// becomes the texture manager's origin label, totalBytes the bytes of its mips, the lock count 0.
void describe(dx9rend::EngineTexture* tex, const unsigned int desc[7])
{
    tex->lockCount = 0;
    std::memcpy(&tex->width, desc, 0x1C);
    tex->name = dx9rend::textureManagerOriginLabel();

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

// Releases any D3D9 texture `tex` holds, as attach replaces it.
void dropD3D9(dx9rend::EngineTexture* tex)
{
    if (tex->baseTexture)
    {
        dx9rend::resourceTrackerRemove(0, tex->baseTexture);
        tex->baseTexture->Release();
        tex->baseTexture = 0;
    }
}

bool blockFormat(uint32_t d3dFormat)
{
    return d3dFormat == d3dDXT1 || d3dFormat == d3dDXT2 || d3dFormat == d3dDXT3 ||
           d3dFormat == d3dDXT4 || d3dFormat == d3dDXT5 || d3dFormat == d3dATI1;
}

// The bytes of one row of texels (of 4x4 blocks for a block format) of a CPU image level.
uint64_t cpuRowBytes(uint32_t d3dFormat, uint32_t width)
{
    const uint64_t bpp = static_cast<uint64_t>(dx9rend::bitsPerPixel(d3dFormat));
    if (blockFormat(d3dFormat))
        return (std::max(width, 1u) + 3u) / 4u * 4u * 4u * bpp / 8u;
    return std::max(width, 1u) * bpp / 8u;
}

uint32_t chainLength(uint32_t width, uint32_t height, uint32_t depth)
{
    uint32_t n = 1;
    while (width > 1 || height > 1 || depth > 1)
    {
        width >>= 1;
        height >>= 1;
        depth >>= 1;
        ++n;
    }
    return n;
}

// The levels an image of `mips` levels (0: the full chain, as D3D9 reads it) has.
uint32_t levelsOf(uint32_t mips, uint32_t width, uint32_t height, uint32_t depth)
{
    const uint32_t full = chainLength(width, height, depth);
    return mips && mips < full ? mips : full;
}

// Counts a refused copy and logs the first few, with the reason.
void refuseCopy(const char* why)
{
    static unsigned int refused = 0;
    if (++refused <= 8)
    {
        std::fprintf(stderr, "[rend-vk] texture copy %u refused: %s\n", refused, why);
        std::fflush(stderr);
    }
}

} // namespace

void attach(dx9rend::EngineTexture* tex, gfx::Texture gpu, const unsigned int desc[7])
{
    dropD3D9(tex);
    ++g_images;  // holders of texture indices refresh (images)
    dx9rend::textureReleaseImage(tex);
    tex->gpuTexture = gpu;
    describe(tex, desc);
}

void attachCpu(dx9rend::EngineTexture* tex, std::vector<unsigned char>& levels, const unsigned int desc[7])
{
    dropD3D9(tex);
    dx9rend::textureReleaseImage(tex);
    tex->cpuImage.swap(levels);
    describe(tex, desc);
}

uint64_t cpuLevelBytes(uint32_t d3dFormat, uint32_t width, uint32_t height, uint32_t depth)
{
    const uint64_t rows = blockFormat(d3dFormat) ? (std::max(height, 1u) + 3u) / 4u : std::max(height, 1u);
    return cpuRowBytes(d3dFormat, width) * rows * std::max(depth, 1u);
}

uint64_t cpuImageBytes(const ImageDesc& image)
{
    const uint32_t levels = levelsOf(image.mipLevels, image.width, image.height, image.depth);
    uint64_t bytes = 0;
    for (uint32_t mip = 0; mip < levels; ++mip)
        bytes += cpuLevelBytes(image.d3dFormat, image.width >> mip, image.height >> mip,
                               std::max(image.depth >> mip, 1u));
    return bytes * (image.resourceType == 5 ? 6u : 1u);
}

uint64_t cpuLevelOffset(const dx9rend::EngineTexture* tex, uint32_t mip, uint32_t face)
{
    const bool cube = tex->resourceType == 5;
    const uint32_t layer = face == 0x7FFFFFFFu ? 0u : face;
    const uint32_t levels = levelsOf(tex->mipLevels, tex->width, tex->height, tex->depth);
    if (mip >= levels || layer >= (cube ? 6u : 1u))
        return ~0ull;
    uint64_t faceBytes = 0, offset = 0;
    for (uint32_t m = 0; m < levels; ++m)
    {
        const uint64_t bytes = cpuLevelBytes(tex->format, tex->width >> m, tex->height >> m,
                                             std::max(tex->depth >> m, 1u));
        if (m < mip)
            offset += bytes;
        faceBytes += bytes;
    }
    offset += faceBytes * layer;
    return offset + cpuLevelBytes(tex->format, tex->width >> mip, tex->height >> mip, 1) <=
                   tex->cpuImage.size() ? offset : ~0ull;
}

bool canMake(uint32_t d3dFormat)
{
    gfx::Format format;
    gfx::Swizzle swizzle;
    return loadFormat(d3dFormat, format, swizzle);
}

bool makeImage(dx9rend::EngineTexture* tex, const ImageDesc& image, const unsigned int desc[7])
{
    if (image.pool == 2)
    {
        std::vector<unsigned char> levels(static_cast<size_t>(cpuImageBytes(image)), 0);
        attachCpu(tex, levels, desc);
        return true;
    }
    gfx::Device* const device = rendvk::device();
    gfx::TextureDesc td;
    if (!device || !loadFormat(image.d3dFormat, td.format, td.swizzle))
        return false;
    const bool cube = image.resourceType == 5;
    const bool volume = image.resourceType == 4;
    td.type = cube ? gfx::TextureType::cube : volume ? gfx::TextureType::tex3D : gfx::TextureType::tex2D;
    // copySource: a lock reads a level back (textureLockImage).
    td.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::copySource;
    td.width = image.width;
    td.height = cube ? image.width : image.height;
    td.depth = volume ? image.depth : 1;
    td.mipLevels = levelsOf(image.mipLevels, td.width, td.height, td.depth);
    td.layers = cube ? 6 : 1;
    td.name = image.name ? image.name : "code-made texture";
    const gfx::Texture gpu = device->createTexture(td);
    if (!gpu)
        return false;
    // D3D9 creates a texture zeroed; ours is filled before anything samples it.
    std::vector<unsigned char> zeros;
    for (uint32_t layer = 0; layer < td.layers; ++layer)
        for (uint32_t mip = 0; mip < td.mipLevels; ++mip)
        {
            const uint64_t bytes = mipBytes(td.format, td.width >> mip, td.height >> mip,
                                            volume ? std::max(td.depth >> mip, 1u) : 1u);
            if (zeros.size() < bytes)
                zeros.assign(static_cast<size_t>(bytes), 0);
            device->upload(gpu, mip, layer, zeros.data());
            countUpload(Upload::created, bytes);
        }
    attach(tex, gpu, desc);
    return true;
}

gfx::Texture createImage2D(uint32_t width, uint32_t height, uint32_t d3dFormat, const void* pixels,
                           uint32_t rowPitch, const char* name)
{
    gfx::Device* const device = rendvk::device();
    gfx::TextureDesc td;
    if (!device || !width || !height || !loadFormat(d3dFormat, td.format, td.swizzle))
        return gfx::Texture();
    // copySource: an EngineTexture holding it can be locked (textureLockImage).
    td.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::copySource;
    td.width = width;
    td.height = height;
    td.name = name;
    const gfx::Texture gpu = device->createTexture(td);
    if (!gpu)
        return gpu;
    const bool expand = expandsTo8(d3dFormat);
    std::vector<unsigned char> level;
    if (!pixels || expand)
    {
        level.assign(static_cast<size_t>(mipBytes(td.format, width, height, 1)), 0);
        if (pixels)
            for (uint32_t y = 0; y < height; ++y)
                expand16(d3dFormat, static_cast<const unsigned char*>(pixels) + static_cast<size_t>(y) * rowPitch,
                         width, level.data() + static_cast<size_t>(y) * width * 4u);
        device->upload(gpu, 0, 0, level.data());
    }
    else
        device->upload(gpu, 0, 0, pixels, rowPitch);
    countUpload(Upload::created, mipBytes(td.format, width, height, 1));
    return gpu;
}

dx9rend::EngineTexture* createFilled(uint32_t width, uint32_t height, uint32_t d3dFormat,
                                     const void* pixels, uint32_t rowPitch)
{
    const gfx::Texture gpu = createImage2D(width, height, d3dFormat, pixels, rowPitch, "font atlas");
    if (!gpu)
        return nullptr;
    void* const storage = ::renddx9abi::engineAlloc(sizeof(dx9rend::EngineTexture));
    if (!storage)
    {
        rendvk::device()->destroy(gpu);
        return nullptr;
    }
    dx9rend::EngineTexture* const tex = dx9rend::textureCtor(storage);
    tex->pool = 1;  // D3DPOOL_MANAGED: device-loss listeners leave it alone
    const unsigned int desc[7] = {width, height, 1, 1, d3dFormat, 3, 0x7FFFFFFF};
    attach(tex, gpu, desc);
    return tex;
}

bool copyRegion(const dx9rend::EngineTexture* source, const int* rect, dx9rend::EngineTexture* target,
                int x, int y)
{
    gfx::Device* const device = rendvk::device();
    if (!device)
    {
        refuseCopy("no graphics device");
        return false;
    }
    if (!source || source->cpuImage.empty())
    {
        refuseCopy("the source is not a system-memory texture");
        return false;
    }
    if (!target || !target->gpuTexture)
    {
        refuseCopy("the target has no GPU texture");
        return false;
    }
    if (source->format != target->format || expandsTo8(source->format))
    {
        refuseCopy("the formats differ, or are stored expanded");
        return false;
    }
    const int left = rect ? rect[0] : 0, top = rect ? rect[1] : 0;
    const int right = rect ? rect[2] : static_cast<int>(source->width);
    const int bottom = rect ? rect[3] : static_cast<int>(source->height);
    if (left < 0 || top < 0 || right <= left || bottom <= top || right > static_cast<int>(source->width) ||
        bottom > static_cast<int>(source->height) || x < 0 || y < 0)
    {
        refuseCopy("the rectangle is outside the source");
        return false;
    }
    const uint32_t block = blockFormat(source->format) ? 4u : 1u;
    const uint64_t row = cpuRowBytes(source->format, source->width);
    const uint64_t texelBytes = cpuRowBytes(source->format, block);  // one texel, or one block
    const unsigned char* const bits = source->cpuImage.data() + static_cast<uint64_t>(top) / block * row +
                                      static_cast<uint64_t>(left) / block * texelBytes;
    if (!device->uploadRegion(target->gpuTexture, 0, 0, static_cast<uint32_t>(x), static_cast<uint32_t>(y),
                              static_cast<uint32_t>(right - left), static_cast<uint32_t>(bottom - top), bits,
                              static_cast<uint32_t>(row)))
    {
        refuseCopy("the target refused the region");
        return false;
    }
    countUpload(Upload::region, cpuLevelBytes(source->format, static_cast<uint32_t>(right - left),
                                              static_cast<uint32_t>(bottom - top), 1));
    return true;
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

} // namespace texture
} // namespace rendvk
