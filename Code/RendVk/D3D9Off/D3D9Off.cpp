// rend-rewrite: the D3D9-off stand-in; see D3D9Off.h.
#include "D3D9Off.h"
#include "Bridge.h"
#include "Census.h"
#include "Generated/D3D9OffGenerated.h"
#include "../Gfx/Device.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

// The forwarding layer's unwrap (GeneratedNative/ForwardWrappers.cpp, linked into the same
// library): the renderer's texture pointer is the wrapper of a stand-in texture, which it returns.
namespace sub {
struct IDirect3DBaseTexture9;
}
namespace bf2fwd {
IDirect3DBaseTexture9* Real_IDirect3DBaseTexture9(sub::IDirect3DBaseTexture9* p);
}

// The renderer image's 2D helper makes its pipelines here, once the device exists (Draw2D.cpp).
extern "C" __attribute__((weak)) void rendvk_prepare_pipelines();
// The input script's phase (Platform/InputScript.h), in the client binary only.
extern "C" __attribute__((weak)) bool openbf2InputScriptPhase(char* label, unsigned long size);

namespace rendvk {
namespace d3d9off {

// ---------------------------------------------------------------------------------- counters

namespace {
std::atomic<Counter*> g_counters{nullptr};
std::once_flag g_summaryOnce;

const char* kindText(Kind kind)
{
    switch (kind)
    {
    case Kind::skip: return "skipped";
    case Kind::refuse: return "refused";
    case Kind::note: return "used";
    }
    return "?";
}
} // namespace

Counter::Counter(const char* name, Kind kind) : name_(name), kind_(kind), count_(0), next_(nullptr)
{
    next_ = g_counters.load();
    while (!g_counters.compare_exchange_weak(next_, this)) {}
    std::call_once(g_summaryOnce, [] { std::atexit(printSummary); });
}

void Counter::hit()
{
    if (count_.fetch_add(1) == 0)
    {
        std::fprintf(stderr, "[rend-vk] D3D9 off: %s %s (first call)\n", name_, kindText(kind_));
        std::fflush(stderr);
    }
}

void printSummary()
{
    std::vector<const Counter*> hit;
    for (const Counter* c = g_counters.load(); c; c = c->next_)
        if (c->count_.load())
            hit.push_back(c);
    std::sort(hit.begin(), hit.end(), [](const Counter* a, const Counter* b) {
        return a->count_.load() > b->count_.load();
    });
    std::fprintf(stderr, "[rend-vk] D3D9 off: summary, %zu methods reached\n", hit.size());
    for (const Counter* c : hit)
        std::fprintf(stderr, "[rend-vk]   %10lu  %-8s %s\n", c->count_.load(), kindText(c->kind_), c->name_);
    std::fflush(stderr);
}

namespace {

// ----------------------------------------------------------------------------------- formats

constexpr D3DFORMAT fourcc(char a, char b, char c, char d)
{
    return static_cast<D3DFORMAT>(MAKEFOURCC(a, b, c, d));
}

// Bytes per block and the block's edge in texels (1 for uncompressed formats).
struct FormatInfo
{
    unsigned blockBytes;
    unsigned blockDim;
};

FormatInfo formatInfo(D3DFORMAT format)
{
    switch (static_cast<int>(format))
    {
    case D3DFMT_DXT1:
    case fourcc('A', 'T', 'I', '1'):
        return {8, 4};
    case D3DFMT_DXT2: case D3DFMT_DXT3: case D3DFMT_DXT4: case D3DFMT_DXT5:
    case fourcc('A', 'T', 'I', '2'):
        return {16, 4};
    case fourcc('N', 'U', 'L', 'L'):
        return {0, 1};
    case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_P8: case D3DFMT_R3G3B2: case D3DFMT_A4L4:
        return {1, 1};
    case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4:
    case D3DFMT_X4R4G4B4: case D3DFMT_A8R3G3B2: case D3DFMT_A8L8: case D3DFMT_A8P8:
    case D3DFMT_V8U8: case D3DFMT_L6V5U5: case D3DFMT_L16: case D3DFMT_D16: case D3DFMT_D16_LOCKABLE:
    case D3DFMT_D15S1: case D3DFMT_R16F: case fourcc('D', 'F', '1', '6'):
        return {2, 1};
    case D3DFMT_A16B16G16R16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F:
    case D3DFMT_Q16W16V16U16:
        return {8, 1};
    case D3DFMT_A32B32G32R32F:
        return {16, 1};
    default:
        // Every remaining format the renderer uses is 32 bits per texel: the 8888 and 2-10-10-10
        // colour formats, G16R16(F), R32F, V16U16, Q8W8V8U8 and the 24/32-bit depth formats
        // including INTZ and DF24.
        return {4, 1};
    }
}

// The GPU format and sampling swizzle for a D3D9 colour format (M1.3). False for formats without
// one so far: those textures stay on the CPU, and the first texture of each such format is logged.
// Not mapped yet: ATI2 (whose channel order against BC5 is unchecked), L16, G16R16, A16B16G16R16,
// the bump-map formats, palettes and the depth formats that can be textures (shadow maps, M4).
bool gpuFormat(D3DFORMAT format, gfx::Format& out, gfx::Swizzle& swizzle)
{
    using C = gfx::Component;
    swizzle = gfx::Swizzle();
    const gfx::Swizzle opaque{C::identity, C::identity, C::identity, C::one};
    switch (static_cast<int>(format))
    {
    case D3DFMT_A8R8G8B8: out = gfx::Format::bgra8Unorm; return true;
    case D3DFMT_X8R8G8B8: out = gfx::Format::bgra8Unorm; swizzle = opaque; return true;
    case D3DFMT_A8B8G8R8: out = gfx::Format::rgba8Unorm; return true;
    case D3DFMT_X8B8G8R8: out = gfx::Format::rgba8Unorm; swizzle = opaque; return true;
    case D3DFMT_R5G6B5: out = gfx::Format::r5g6b5Unorm; return true;
    case D3DFMT_A1R5G5B5: out = gfx::Format::a1r5g5b5Unorm; return true;
    case D3DFMT_X1R5G5B5: out = gfx::Format::a1r5g5b5Unorm; swizzle = opaque; return true;
    // Bits 15-12 alpha, 11-8 red, 7-4 green, 3-0 blue, which B4G4R4A4 names blue, green, red, alpha.
    case D3DFMT_A4R4G4B4: out = gfx::Format::b4g4r4a4Unorm; swizzle = {C::g, C::r, C::a, C::b}; return true;
    case D3DFMT_X4R4G4B4: out = gfx::Format::b4g4r4a4Unorm; swizzle = {C::g, C::r, C::a, C::one}; return true;
    case D3DFMT_A2B10G10R10: out = gfx::Format::rgb10a2Unorm; return true;
    case D3DFMT_L8: out = gfx::Format::r8Unorm; swizzle = {C::r, C::r, C::r, C::one}; return true;
    case D3DFMT_A8: out = gfx::Format::r8Unorm; swizzle = {C::zero, C::zero, C::zero, C::r}; return true;
    // Luminance in the low byte, alpha in the high one.
    case D3DFMT_A8L8: out = gfx::Format::rg8Unorm; swizzle = {C::r, C::r, C::r, C::g}; return true;
    case D3DFMT_DXT1: out = gfx::Format::bc1Unorm; return true;
    case D3DFMT_DXT2: case D3DFMT_DXT3: out = gfx::Format::bc2Unorm; return true;
    case D3DFMT_DXT4: case D3DFMT_DXT5: out = gfx::Format::bc3Unorm; return true;
    case fourcc('A', 'T', 'I', '1'): out = gfx::Format::bc4Unorm; return true;
    case D3DFMT_R16F: out = gfx::Format::r16Float; return true;
    case D3DFMT_G16R16F: out = gfx::Format::rg16Float; return true;
    case D3DFMT_A16B16G16R16F: out = gfx::Format::rgba16Float; return true;
    case D3DFMT_R32F: out = gfx::Format::r32Float; return true;
    case D3DFMT_G32R32F: out = gfx::Format::rg32Float; return true;
    case D3DFMT_A32B32G32R32F: out = gfx::Format::rgba32Float; return true;
    default: return false;
    }
}

// "A8R8G8B8", "DXT1", or "fmt%u" for the rest; for the logs.
std::string formatName(D3DFORMAT format)
{
    switch (static_cast<int>(format))
    {
    case D3DFMT_A8R8G8B8: return "A8R8G8B8";
    case D3DFMT_X8R8G8B8: return "X8R8G8B8";
    case D3DFMT_A8B8G8R8: return "A8B8G8R8";
    case D3DFMT_X8B8G8R8: return "X8B8G8R8";
    case D3DFMT_R5G6B5: return "R5G6B5";
    case D3DFMT_A1R5G5B5: return "A1R5G5B5";
    case D3DFMT_X1R5G5B5: return "X1R5G5B5";
    case D3DFMT_A4R4G4B4: return "A4R4G4B4";
    case D3DFMT_X4R4G4B4: return "X4R4G4B4";
    case D3DFMT_A2B10G10R10: return "A2B10G10R10";
    case D3DFMT_L8: return "L8";
    case D3DFMT_A8: return "A8";
    case D3DFMT_A8L8: return "A8L8";
    case D3DFMT_L16: return "L16";
    case D3DFMT_G16R16: return "G16R16";
    case D3DFMT_R16F: return "R16F";
    case D3DFMT_G16R16F: return "G16R16F";
    case D3DFMT_A16B16G16R16F: return "A16B16G16R16F";
    case D3DFMT_R32F: return "R32F";
    case D3DFMT_G32R32F: return "G32R32F";
    case D3DFMT_A32B32G32R32F: return "A32B32G32R32F";
    case D3DFMT_D24S8: return "D24S8";
    case D3DFMT_D24X8: return "D24X8";
    case D3DFMT_D16: return "D16";
    }
    const unsigned f = static_cast<unsigned>(format);
    char text[16];
    if (f > 0xFFFF)
        std::snprintf(text, sizeof(text), "%c%c%c%c", static_cast<char>(f), static_cast<char>(f >> 8),
                      static_cast<char>(f >> 16), static_cast<char>(f >> 24));
    else
        std::snprintf(text, sizeof(text), "fmt%u", f);
    return text;
}

unsigned levelExtent(unsigned extent, unsigned level)
{
    return std::max(1u, extent >> level);
}

unsigned fullChain(unsigned width, unsigned height, unsigned depth = 1)
{
    unsigned extent = std::max(std::max(width, height), depth);
    unsigned levels = 1;
    while (extent > 1)
    {
        extent >>= 1;
        ++levels;
    }
    return levels;
}

// One mip level (or one face of one level) in CPU memory, allocated on first lock.
struct Image
{
    D3DFORMAT format = D3DFMT_UNKNOWN;
    unsigned width = 0, height = 0, depth = 1;
    std::vector<unsigned char> bytes;

    unsigned pitch() const
    {
        const FormatInfo f = formatInfo(format);
        return f.blockBytes * ((width + f.blockDim - 1) / f.blockDim);
    }
    unsigned rows() const
    {
        const FormatInfo f = formatInfo(format);
        return (height + f.blockDim - 1) / f.blockDim;
    }
    std::size_t slicePitch() const { return std::size_t(pitch()) * rows(); }
    std::size_t size() const { return slicePitch() * depth; }

    unsigned char* data()
    {
        if (bytes.empty())
            bytes.resize(size());
        return bytes.data();
    }

    // Byte offset of the block that holds texel (x, y).
    std::size_t offset(unsigned x, unsigned y) const
    {
        const FormatInfo f = formatInfo(format);
        return std::size_t(y / f.blockDim) * pitch() + std::size_t(x / f.blockDim) * f.blockBytes;
    }

    HRESULT lock(D3DLOCKED_RECT* locked, const RECT* rect)
    {
        if (!locked)
            return D3DERR_INVALIDCALL;
        if (size() == 0)
        {
            locked->pBits = nullptr;
            locked->Pitch = 0;
            return D3DERR_INVALIDCALL;
        }
        unsigned char* base = data();
        if (rect)
            base += offset(static_cast<unsigned>(rect->left), static_cast<unsigned>(rect->top));
        locked->pBits = base;
        locked->Pitch = static_cast<INT>(pitch());
        return D3D_OK;
    }
};

std::vector<Image> makeChain(D3DFORMAT format, unsigned width, unsigned height, unsigned depth,
                             unsigned levels)
{
    std::vector<Image> chain(levels);
    for (unsigned l = 0; l < levels; ++l)
    {
        chain[l].format = format;
        chain[l].width = levelExtent(width, l);
        chain[l].height = levelExtent(height, l);
        chain[l].depth = levelExtent(depth, l);
    }
    return chain;
}

// Bytes of a mip chain, for the census.
unsigned long long chainBytes(D3DFORMAT format, unsigned width, unsigned height, unsigned depth, unsigned levels)
{
    unsigned long long total = 0;
    for (const Image& image : makeChain(format, width, height, depth, levels))
        total += image.size();
    return total;
}

class Device;

// ------------------------------------------------------------------------- GPU copies (M1.3)

// A stand-in texture's images (mip levels, layer-major for cube faces) and its GPU copy. Textures
// in the default and managed pools get a GPU texture when their format has a GPU format;
// system-memory and scratch textures stay on the CPU. An image changed through a lock is
// uploaded whole when the texture is looked up for a draw (bridge::texture) and before every
// present. A render-target texture is drawn into on the GPU, so locks do not upload it; a copy
// into it (UpdateSurface, UpdateTexture) does.
struct Mirror
{
    Device* device = nullptr;
    gfx::Texture gpu;
    bool target = false;
    unsigned levels = 0;                 // mip levels per layer
    std::vector<Image*> images;          // layer * levels + mip
    std::vector<unsigned char> writing;  // locked without D3DLOCK_READONLY
    std::vector<unsigned char> dirty;    // changed since the last upload
    bool anyDirty = false;

    void init(unsigned layerCount, unsigned levelCount)
    {
        levels = levelCount;
        images.assign(std::size_t(layerCount) * levelCount, nullptr);
        writing.assign(images.size(), 0);
        dirty.assign(images.size(), 0);
    }
    void lock(unsigned i, DWORD flags)
    {
        if (gpu && !target && i < writing.size() && !(flags & D3DLOCK_READONLY))
            writing[i] = 1;
    }
    void unlock(unsigned i)
    {
        if (i < writing.size() && writing[i])
        {
            writing[i] = 0;
            markDirty(i);
        }
    }
    void markDirty(unsigned i);  // defined after Device
    void markAll()
    {
        for (unsigned i = 0; i < images.size(); ++i)
            markDirty(i);
    }
};

// Destroys a mirror's GPU texture and forgets it (defined after Device).
void releaseMirror(Mirror& mirror);

// -------------------------------------------------------------------------------- resources

// Shared state of every IDirect3DResource9 implementation.
struct ResourceInfo
{
    Device* device = nullptr;
    DWORD usage = 0;
    D3DPOOL pool = D3DPOOL_DEFAULT;
    DWORD priority = 0;
};

// Census description of a resource for creation and lock records: kind, format, pool, usage and,
// for a lock, its flags ("tex2D DXT1 managed", "vb default dynamic+writeonly lock discard").
std::string resourceText(const char* kind, D3DFORMAT format, DWORD usage, D3DPOOL pool, bool lock = false,
                         DWORD lockFlags = 0)
{
    std::string text = kind;
    const unsigned f = static_cast<unsigned>(format);
    char name[16];
    if (format == D3DFMT_INDEX16)
        text += " i16";
    else if (format == D3DFMT_INDEX32)
        text += " i32";
    else if (f > 0xFFFF)
    {
        std::snprintf(name, sizeof(name), " %c%c%c%c", static_cast<char>(f), static_cast<char>(f >> 8),
                      static_cast<char>(f >> 16), static_cast<char>(f >> 24));
        text += name;
    }
    else if (f)
    {
        std::snprintf(name, sizeof(name), " fmt%u", f);
        text += name;
    }
    text += pool == D3DPOOL_DEFAULT ? " default" : pool == D3DPOOL_MANAGED ? " managed"
            : pool == D3DPOOL_SYSTEMMEM ? " sysmem" : " scratch";
    std::string flags;
    const auto flag = [&flags](bool on, const char* n) {
        if (on)
            flags += flags.empty() ? n : (std::string("+") + n);
    };
    flag(usage & D3DUSAGE_DYNAMIC, "dynamic");
    flag(usage & D3DUSAGE_WRITEONLY, "writeonly");
    flag(usage & D3DUSAGE_RENDERTARGET, "rt");
    flag(usage & D3DUSAGE_DEPTHSTENCIL, "ds");
    flag(usage & D3DUSAGE_AUTOGENMIPMAP, "autogen");
    if (!flags.empty())
        text += " " + flags;
    if (lock)
    {
        text += lockFlags & D3DLOCK_READONLY      ? " lock ro"
                : lockFlags & D3DLOCK_DISCARD     ? " lock discard"
                : lockFlags & D3DLOCK_NOOVERWRITE ? " lock nooverwrite"
                                                  : " lock";
    }
    return text;
}

HRESULT getDevice(Device* device, IDirect3DDevice9** out);
class Surface;
// Destroys a surface's GPU texture, if it has one (defined after Device).
void releaseGpu(Device* device, Surface* surface);
// Brings a surface's CPU image up to date before a lock: for the back buffer, the frame drawn so far.
void beforeLock(Device* device, Surface* surface);
// The one device, for the bridge (Bridge.h); null while none exists.
Device* g_device = nullptr;

#define RENDVK_RESOURCE_COMMON(rtype)                                                             \
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** out) override                          \
    {                                                                                             \
        return getDevice(info_.device, out);                                                      \
    }                                                                                             \
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return rtype; }                        \
    DWORD STDMETHODCALLTYPE SetPriority(DWORD p) override                                         \
    {                                                                                             \
        const DWORD old = info_.priority;                                                         \
        info_.priority = p;                                                                       \
        return old;                                                                               \
    }                                                                                             \
    DWORD STDMETHODCALLTYPE GetPriority() override { return info_.priority; }                     \
    void STDMETHODCALLTYPE PreLoad() override {}

class Surface final : public Gen_IDirect3DSurface9<Surface>
{
public:
    // `image` is borrowed when the surface is a texture level or a back buffer; otherwise the
    // surface owns its own image.
    Surface(const ResourceInfo& info, Image* image, D3DMULTISAMPLE_TYPE samples, IUnknown* container)
        : info_(info), image_(image), samples_(samples), container_(container)
    {
        if (container)
            setContainer(container);
    }
    Surface(const ResourceInfo& info, const Image& image, D3DMULTISAMPLE_TYPE samples)
        : info_(info), owned_(image), image_(&owned_), samples_(samples), container_(nullptr)
    {
    }
    ~Surface() { releaseGpu(info_.device, this); }

    RENDVK_RESOURCE_COMMON(D3DRTYPE_SURFACE)

    HRESULT STDMETHODCALLTYPE GetContainer(REFIID iid, void** out) override;

    HRESULT STDMETHODCALLTYPE GetDesc(D3DSURFACE_DESC* desc) override
    {
        if (!desc)
            return D3DERR_INVALIDCALL;
        desc->Format = image_->format;
        desc->Type = D3DRTYPE_SURFACE;
        desc->Usage = info_.usage;
        desc->Pool = info_.pool;
        desc->MultiSampleType = samples_;
        desc->MultiSampleQuality = 0;
        desc->Width = image_->width;
        desc->Height = image_->height;
        return D3D_OK;
    }

    HRESULT STDMETHODCALLTYPE LockRect(D3DLOCKED_RECT* locked, const RECT* rect, DWORD flags) override
    {
        if (census::enabled())
            census::record("LockRect",
                           resourceText(isTextureLevel() ? "texlevel" : "surface", image_->format, info_.usage,
                                        info_.pool, true, flags).c_str(),
                           image_->size());
        beforeLock(info_.device, this);
        const HRESULT hr = image_->lock(locked, rect);
        if (SUCCEEDED(hr) && mirror_)
            mirror_->lock(sub_, flags);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE UnlockRect() override
    {
        if (mirror_)
            mirror_->unlock(sub_);
        return D3D_OK;
    }

    // Past the end of the subset's IDirect3DSurface9.
    HRESULT STDMETHODCALLTYPE GetDC(HDC* dc) override
    {
        static Counter counter("IDirect3DSurface9::GetDC", Kind::refuse);
        counter.hit();
        if (dc)
            *dc = nullptr;
        return D3DERR_INVALIDCALL;
    }
    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC) override { return D3D_OK; }

    const Image& image() const { return *image_; }
    Image& image() { return *image_; }
    bool isTextureLevel() const { return container_ != nullptr; }
    DWORD usage() const { return info_.usage; }

    // The GPU texture of a depth surface or a render target made on its own (not a texture
    // level); the null handle for other surfaces, and if the format has no GPU format.
    gfx::Texture gpu() const { return gpu_; }
    void setGpu(gfx::Texture texture) { gpu_ = texture; }

    // A texture level: its container's mirror and the image's index in it.
    void setMirror(Mirror* mirror, unsigned index)
    {
        mirror_ = mirror;
        sub_ = index;
    }
    Mirror* mirror() const { return mirror_; }
    unsigned mirrorIndex() const { return sub_; }

private:
    ResourceInfo info_;
    gfx::Texture gpu_;
    Mirror* mirror_ = nullptr;
    unsigned sub_ = 0;
    Image owned_;
    Image* image_;
    D3DMULTISAMPLE_TYPE samples_;
    IUnknown* container_;
};

class Texture final : public Gen_IDirect3DTexture9<Texture>
{
public:
    Texture(const ResourceInfo& info, D3DFORMAT format, unsigned width, unsigned height, unsigned levels)
        : info_(info), levels_(makeChain(format, width, height, 1, levels)), surfaces_(levels, nullptr)
    {
        mirror_.init(1, levels);
        for (unsigned l = 0; l < levels; ++l)
            mirror_.images[l] = &levels_[l];
    }
    ~Texture()
    {
        releaseMirror(mirror_);
        for (Surface* s : surfaces_)
            delete s;
    }

    RENDVK_RESOURCE_COMMON(D3DRTYPE_TEXTURE)

    Mirror& mirror() { return mirror_; }

    DWORD STDMETHODCALLTYPE SetLOD(DWORD lod) override
    {
        const DWORD old = lod_;
        lod_ = lod;
        return old;
    }
    DWORD STDMETHODCALLTYPE GetLOD() override { return lod_; }
    DWORD STDMETHODCALLTYPE GetLevelCount() override { return static_cast<DWORD>(levels_.size()); }
    HRESULT STDMETHODCALLTYPE SetAutoGenFilterType(D3DTEXTUREFILTERTYPE f) override
    {
        filter_ = f;
        return D3D_OK;
    }
    D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override { return filter_; }

    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC* desc) override
    {
        Surface* s = surface(level);
        return s ? s->GetDesc(desc) : D3DERR_INVALIDCALL;
    }
    HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT level, IDirect3DSurface9** out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        Surface* s = surface(level);
        *out = s;
        if (!s)
            return D3DERR_INVALIDCALL;
        s->AddRef();
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE LockRect(UINT level, D3DLOCKED_RECT* locked, const RECT* rect, DWORD flags) override
    {
        if (level >= levels_.size())
            return D3DERR_INVALIDCALL;
        if (census::enabled())
            census::record("LockRect", resourceText("tex2D", levels_[level].format, info_.usage, info_.pool, true,
                                                    flags).c_str(),
                           levels_[level].size());
        const HRESULT hr = levels_[level].lock(locked, rect);
        if (SUCCEEDED(hr))
            mirror_.lock(level, flags);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE UnlockRect(UINT level) override
    {
        if (level >= levels_.size())
            return D3DERR_INVALIDCALL;
        mirror_.unlock(level);
        return D3D_OK;
    }
    // Past the end of the subset's IDirect3DTexture9.
    HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT*) override
    {
        if (!mirror_.target)
            mirror_.markAll();
        return D3D_OK;
    }

private:
    Surface* surface(UINT level)
    {
        if (level >= levels_.size())
            return nullptr;
        if (!surfaces_[level])
        {
            surfaces_[level] = new Surface(info_, &levels_[level], D3DMULTISAMPLE_NONE,
                                           static_cast<IDirect3DTexture9*>(this));
            surfaces_[level]->setMirror(&mirror_, level);
        }
        return surfaces_[level];
    }

    ResourceInfo info_;
    std::vector<Image> levels_;
    std::vector<Surface*> surfaces_;
    Mirror mirror_;
    DWORD lod_ = 0;
    D3DTEXTUREFILTERTYPE filter_ = D3DTEXF_LINEAR;
};

class CubeTexture final : public Gen_IDirect3DCubeTexture9<CubeTexture>
{
public:
    CubeTexture(const ResourceInfo& info, D3DFORMAT format, unsigned edge, unsigned levels)
        : info_(info), levels_(levels)
    {
        mirror_.init(6, levels);
        for (int face = 0; face < 6; ++face)
        {
            faces_[face] = makeChain(format, edge, edge, 1, levels);
            surfaces_[face].assign(levels, nullptr);
            for (unsigned l = 0; l < levels; ++l)
                mirror_.images[face * levels + l] = &faces_[face][l];
        }
    }
    ~CubeTexture()
    {
        releaseMirror(mirror_);
        for (auto& face : surfaces_)
            for (Surface* s : face)
                delete s;
    }

    RENDVK_RESOURCE_COMMON(D3DRTYPE_CUBETEXTURE)

    Mirror& mirror() { return mirror_; }

    DWORD STDMETHODCALLTYPE SetLOD(DWORD lod) override
    {
        const DWORD old = lod_;
        lod_ = lod;
        return old;
    }
    DWORD STDMETHODCALLTYPE GetLOD() override { return lod_; }
    DWORD STDMETHODCALLTYPE GetLevelCount() override { return levels_; }
    HRESULT STDMETHODCALLTYPE SetAutoGenFilterType(D3DTEXTUREFILTERTYPE f) override
    {
        filter_ = f;
        return D3D_OK;
    }
    D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override { return filter_; }

    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC* desc) override
    {
        Surface* s = surface(D3DCUBEMAP_FACE_POSITIVE_X, level);
        return s ? s->GetDesc(desc) : D3DERR_INVALIDCALL;
    }
    HRESULT STDMETHODCALLTYPE GetCubeMapSurface(D3DCUBEMAP_FACES face, UINT level, IDirect3DSurface9** out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        Surface* s = surface(face, level);
        *out = s;
        if (!s)
            return D3DERR_INVALIDCALL;
        s->AddRef();
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE LockRect(D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT* locked,
                                       const RECT* rect, DWORD flags) override
    {
        if (static_cast<unsigned>(face) >= 6 || level >= levels_)
            return D3DERR_INVALIDCALL;
        if (census::enabled())
            census::record("LockRect", resourceText("cube", faces_[face][level].format, info_.usage, info_.pool,
                                                    true, flags).c_str(),
                           faces_[face][level].size());
        const HRESULT hr = faces_[face][level].lock(locked, rect);
        if (SUCCEEDED(hr))
            mirror_.lock(face * levels_ + level, flags);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE UnlockRect(D3DCUBEMAP_FACES face, UINT level) override
    {
        if (static_cast<unsigned>(face) >= 6 || level >= levels_)
            return D3DERR_INVALIDCALL;
        mirror_.unlock(face * levels_ + level);
        return D3D_OK;
    }
    // Past the end of the subset's IDirect3DCubeTexture9.
    HRESULT STDMETHODCALLTYPE AddDirtyRect(D3DCUBEMAP_FACES face, const RECT*) override
    {
        if (!mirror_.target && static_cast<unsigned>(face) < 6)
            for (unsigned l = 0; l < levels_; ++l)
                mirror_.markDirty(face * levels_ + l);
        return D3D_OK;
    }

private:
    Surface* surface(D3DCUBEMAP_FACES face, UINT level)
    {
        if (static_cast<unsigned>(face) >= 6 || level >= levels_)
            return nullptr;
        Surface*& s = surfaces_[face][level];
        if (!s)
        {
            s = new Surface(info_, &faces_[face][level], D3DMULTISAMPLE_NONE,
                            static_cast<IDirect3DCubeTexture9*>(this));
            s->setMirror(&mirror_, face * levels_ + level);
        }
        return s;
    }

    ResourceInfo info_;
    unsigned levels_;
    std::vector<Image> faces_[6];
    std::vector<Surface*> surfaces_[6];
    Mirror mirror_;
    DWORD lod_ = 0;
    D3DTEXTUREFILTERTYPE filter_ = D3DTEXF_LINEAR;
};

class VolumeTexture final : public Gen_IDirect3DVolumeTexture9<VolumeTexture>
{
public:
    VolumeTexture(const ResourceInfo& info, D3DFORMAT format, unsigned width, unsigned height,
                  unsigned depth, unsigned levels)
        : info_(info), levels_(makeChain(format, width, height, depth, levels))
    {
        mirror_.init(1, levels);
        for (unsigned l = 0; l < levels; ++l)
            mirror_.images[l] = &levels_[l];
    }
    ~VolumeTexture() { releaseMirror(mirror_); }

    RENDVK_RESOURCE_COMMON(D3DRTYPE_VOLUMETEXTURE)

    Mirror& mirror() { return mirror_; }

    DWORD STDMETHODCALLTYPE SetLOD(DWORD lod) override
    {
        const DWORD old = lod_;
        lod_ = lod;
        return old;
    }
    DWORD STDMETHODCALLTYPE GetLOD() override { return lod_; }
    DWORD STDMETHODCALLTYPE GetLevelCount() override { return static_cast<DWORD>(levels_.size()); }
    HRESULT STDMETHODCALLTYPE SetAutoGenFilterType(D3DTEXTUREFILTERTYPE f) override
    {
        filter_ = f;
        return D3D_OK;
    }
    D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override { return filter_; }

    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DVOLUME_DESC* desc) override
    {
        if (!desc || level >= levels_.size())
            return D3DERR_INVALIDCALL;
        const Image& image = levels_[level];
        desc->Format = image.format;
        desc->Type = D3DRTYPE_VOLUME;
        desc->Usage = info_.usage;
        desc->Pool = info_.pool;
        desc->Width = image.width;
        desc->Height = image.height;
        desc->Depth = image.depth;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE LockBox(UINT level, D3DLOCKED_BOX* locked, const D3DBOX* box, DWORD flags) override
    {
        if (!locked || level >= levels_.size())
            return D3DERR_INVALIDCALL;
        Image& image = levels_[level];
        if (image.size() == 0)
            return D3DERR_INVALIDCALL;
        if (census::enabled())
            census::record("LockBox", resourceText("volume", image.format, info_.usage, info_.pool, true,
                                                   flags).c_str(),
                           image.size());
        unsigned char* base = image.data();
        if (box)
            base += box->Front * image.slicePitch() + image.offset(box->Left, box->Top);
        locked->pBits = base;
        locked->RowPitch = static_cast<INT>(image.pitch());
        locked->SlicePitch = static_cast<INT>(image.slicePitch());
        mirror_.lock(level, flags);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE UnlockBox(UINT level) override
    {
        if (level >= levels_.size())
            return D3DERR_INVALIDCALL;
        mirror_.unlock(level);
        return D3D_OK;
    }
    // Past the end of the subset's IDirect3DVolumeTexture9.
    HRESULT STDMETHODCALLTYPE AddDirtyBox(const D3DBOX*) override
    {
        if (!mirror_.target)
            mirror_.markAll();
        return D3D_OK;
    }

private:
    ResourceInfo info_;
    std::vector<Image> levels_;
    Mirror mirror_;
    DWORD lod_ = 0;
    D3DTEXTUREFILTERTYPE filter_ = D3DTEXF_LINEAR;
};

template <class Derived, template <class> class Gen, class Desc, D3DRESOURCETYPE Type>
class BufferBase : public Gen<Derived>
{
public:
    BufferBase(const ResourceInfo& info, UINT length, D3DFORMAT format = D3DFMT_UNKNOWN)
        : info_(info), bytes_(length), indexFormat_(format)
    {
    }

    RENDVK_RESOURCE_COMMON(Type)

    HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT size, void** data, DWORD flags) override
    {
        if (!data || offset > bytes_.size() || (size && offset + size > bytes_.size()))
            return D3DERR_INVALIDCALL;
        if (census::enabled())
            census::record("Lock",
                           resourceText(Type == D3DRTYPE_VERTEXBUFFER ? "vb" : "ib", indexFormat_, info_.usage,
                                        info_.pool, true, flags).c_str(),
                           size ? size : bytes_.size() - offset);
        *data = bytes_.data() + offset;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE Unlock() override { return D3D_OK; }

protected:
    void fillDesc(Desc* desc) const
    {
        desc->Type = Type;
        desc->Usage = info_.usage;
        desc->Pool = info_.pool;
        desc->Size = static_cast<UINT>(bytes_.size());
    }

    ResourceInfo info_;
    std::vector<unsigned char> bytes_;
    D3DFORMAT indexFormat_;   // for the census; D3DFMT_UNKNOWN for vertex buffers
};

class VertexBuffer final
    : public BufferBase<VertexBuffer, Gen_IDirect3DVertexBuffer9, D3DVERTEXBUFFER_DESC, D3DRTYPE_VERTEXBUFFER>
{
public:
    VertexBuffer(const ResourceInfo& info, UINT length, DWORD fvf) : BufferBase(info, length), fvf_(fvf) {}
    ~VertexBuffer() {}

    HRESULT STDMETHODCALLTYPE GetDesc(D3DVERTEXBUFFER_DESC* desc) override
    {
        if (!desc)
            return D3DERR_INVALIDCALL;
        fillDesc(desc);
        desc->Format = D3DFMT_VERTEXDATA;
        desc->FVF = fvf_;
        return D3D_OK;
    }

private:
    DWORD fvf_;
};

class IndexBuffer final
    : public BufferBase<IndexBuffer, Gen_IDirect3DIndexBuffer9, D3DINDEXBUFFER_DESC, D3DRTYPE_INDEXBUFFER>
{
public:
    IndexBuffer(const ResourceInfo& info, UINT length, D3DFORMAT format)
        : BufferBase(info, length, format), format_(format)
    {
    }
    ~IndexBuffer() {}

    HRESULT STDMETHODCALLTYPE GetDesc(D3DINDEXBUFFER_DESC* desc) override
    {
        if (!desc)
            return D3DERR_INVALIDCALL;
        fillDesc(desc);
        desc->Format = format_;
        return D3D_OK;
    }

private:
    D3DFORMAT format_;
};

// ---------------------------------------------------------------- declarations, shaders, queries

class VertexDeclaration final : public Gen_IDirect3DVertexDeclaration9<VertexDeclaration>
{
public:
    VertexDeclaration(Device* device, const D3DVERTEXELEMENT9* elements) : device_(device)
    {
        // Copies up to and including D3DDECL_END.
        for (;; ++elements)
        {
            elements_.push_back(*elements);
            if (elements->Stream == 0xFF)
                break;
        }
    }
    ~VertexDeclaration() {}

    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** out) override { return getDevice(device_, out); }
    HRESULT STDMETHODCALLTYPE GetDeclaration(D3DVERTEXELEMENT9* out, UINT* count) override
    {
        if (!count)
            return D3DERR_INVALIDCALL;
        if (out)
            std::copy(elements_.begin(), elements_.end(), out);
        *count = static_cast<UINT>(elements_.size());
        return D3D_OK;
    }

private:
    Device* device_;
    std::vector<D3DVERTEXELEMENT9> elements_;
};

// Copies shader bytecode up to and including its end token.
std::vector<DWORD> copyBytecode(const DWORD* function)
{
    std::vector<DWORD> code;
    if (!function)
        return code;
    for (;; ++function)
    {
        code.push_back(*function);
        if (*function == 0x0000FFFF)
            break;
    }
    return code;
}

template <class Derived, template <class> class Gen>
class ShaderBase : public Gen<Derived>
{
public:
    ShaderBase(Device* device, const DWORD* function) : device_(device), code_(copyBytecode(function)) {}

    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** out) override { return getDevice(device_, out); }
    HRESULT STDMETHODCALLTYPE GetFunction(void* data, UINT* size) override
    {
        if (!size)
            return D3DERR_INVALIDCALL;
        const UINT bytes = static_cast<UINT>(code_.size() * sizeof(DWORD));
        if (data)
        {
            if (*size < bytes)
                return D3DERR_INVALIDCALL;
            std::memcpy(data, code_.data(), bytes);
        }
        *size = bytes;
        return D3D_OK;
    }

private:
    Device* device_;
    std::vector<DWORD> code_;
};

class VertexShader final : public ShaderBase<VertexShader, Gen_IDirect3DVertexShader9>
{
public:
    using ShaderBase::ShaderBase;
    ~VertexShader() {}
};

class PixelShader final : public ShaderBase<PixelShader, Gen_IDirect3DPixelShader9>
{
public:
    using ShaderBase::ShaderBase;
    ~PixelShader() {}
};

DWORD queryDataSize(D3DQUERYTYPE type)
{
    switch (type)
    {
    case D3DQUERYTYPE_VCACHE: return sizeof(D3DDEVINFO_VCACHE);
    case D3DQUERYTYPE_TIMESTAMP: return sizeof(UINT64);
    case D3DQUERYTYPE_TIMESTAMPFREQ: return sizeof(UINT64);
    case D3DQUERYTYPE_TIMESTAMPDISJOINT: return sizeof(BOOL);
    case D3DQUERYTYPE_EVENT: return sizeof(BOOL);
    case D3DQUERYTYPE_OCCLUSION: return sizeof(DWORD);
    default: return sizeof(DWORD);
    }
}

// Every query completes at once. Occlusion queries report zero visible pixels, events report
// done, timestamps report zero.
class Query final : public Gen_IDirect3DQuery9<Query>
{
public:
    Query(Device* device, D3DQUERYTYPE type) : device_(device), type_(type) {}
    ~Query() {}

    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** out) override { return getDevice(device_, out); }
    D3DQUERYTYPE STDMETHODCALLTYPE GetType() override { return type_; }
    DWORD STDMETHODCALLTYPE GetDataSize() override { return queryDataSize(type_); }
    HRESULT STDMETHODCALLTYPE GetData(void* data, DWORD size, DWORD) override
    {
        static Counter counter("IDirect3DQuery9::GetData (answers at once, zero pixels)", Kind::note);
        counter.hit();
        if (data && size)
        {
            std::memset(data, 0, size);
            if (type_ == D3DQUERYTYPE_EVENT && size >= sizeof(BOOL))
                *static_cast<BOOL*>(data) = TRUE;
            if (type_ == D3DQUERYTYPE_TIMESTAMPFREQ && size >= sizeof(UINT64))
                *static_cast<UINT64*>(data) = 1000000000ull;
        }
        return S_OK;
    }

private:
    Device* device_;
    D3DQUERYTYPE type_;
};

// ------------------------------------------------------------------------- adapter and modes

void desktopMode(D3DDISPLAYMODE* mode)
{
    mode->Width = 1280;
    mode->Height = 800;
    mode->RefreshRate = 60;
    mode->Format = D3DFMT_X8R8G8B8;
    if (SDL_WasInit(SDL_INIT_VIDEO))
    {
        if (const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay()))
        {
            mode->Width = static_cast<UINT>(m->w);
            mode->Height = static_cast<UINT>(m->h);
            mode->RefreshRate = static_cast<UINT>(m->refresh_rate + 0.5f);
        }
    }
}

// The fullscreen modes SDL reports for the primary display, largest first; the desktop mode when
// SDL has none.
std::vector<D3DDISPLAYMODE> displayModes()
{
    std::vector<D3DDISPLAYMODE> modes;
    if (SDL_WasInit(SDL_INIT_VIDEO))
    {
        int count = 0;
        if (SDL_DisplayMode** list = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &count))
        {
            for (int i = 0; i < count; ++i)
            {
                D3DDISPLAYMODE mode;
                mode.Width = static_cast<UINT>(list[i]->w);
                mode.Height = static_cast<UINT>(list[i]->h);
                mode.RefreshRate = static_cast<UINT>(list[i]->refresh_rate + 0.5f);
                mode.Format = D3DFMT_X8R8G8B8;
                modes.push_back(mode);
            }
            SDL_free(list);
        }
    }
    if (modes.empty())
    {
        D3DDISPLAYMODE mode;
        desktopMode(&mode);
        modes.push_back(mode);
    }
    return modes;
}

bool isDisplayFormat(D3DFORMAT format)
{
    return format == D3DFMT_X8R8G8B8 || format == D3DFMT_A8R8G8B8;
}

// The capabilities of a Shader Model 3 class GPU, as DXVK reports them. Nothing executes, so
// these only steer which paths the renderer chooses.
void fillCaps(D3DCAPS9* caps)
{
    std::memset(caps, 0, sizeof(*caps));
    caps->DeviceType = D3DDEVTYPE_HAL;
    caps->AdapterOrdinal = 0;
    caps->Caps2 = D3DCAPS2_CANAUTOGENMIPMAP | D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_FULLSCREENGAMMA |
                  D3DCAPS2_CANCALIBRATEGAMMA;
    caps->Caps3 = D3DCAPS3_ALPHA_FULLSCREEN_FLIP_OR_DISCARD | D3DCAPS3_LINEAR_TO_SRGB_PRESENTATION |
                  D3DCAPS3_COPY_TO_VIDMEM | D3DCAPS3_COPY_TO_SYSTEMMEM;
    caps->PresentationIntervals = D3DPRESENT_INTERVAL_IMMEDIATE | D3DPRESENT_INTERVAL_ONE |
                                  D3DPRESENT_INTERVAL_TWO | D3DPRESENT_INTERVAL_THREE |
                                  D3DPRESENT_INTERVAL_FOUR;
    caps->CursorCaps = D3DCURSORCAPS_COLOR;
    caps->DevCaps = D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_EXECUTEVIDEOMEMORY |
                    D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TLVERTEXVIDEOMEMORY |
                    D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY |
                    D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_CANRENDERAFTERFLIP |
                    D3DDEVCAPS_TEXTURENONLOCALVIDMEM | D3DDEVCAPS_DRAWPRIMITIVES2 |
                    D3DDEVCAPS_DRAWPRIMITIVES2EX | D3DDEVCAPS_HWTRANSFORMANDLIGHT |
                    D3DDEVCAPS_CANBLTSYSTONONLOCAL | D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_PUREDEVICE;
    caps->PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
                              D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE |
                              D3DPMISCCAPS_CLIPPLANESCALEDPOINTS | D3DPMISCCAPS_TSSARGTEMP |
                              D3DPMISCCAPS_BLENDOP | D3DPMISCCAPS_INDEPENDENTWRITEMASKS |
                              D3DPMISCCAPS_PERSTAGECONSTANT | D3DPMISCCAPS_FOGANDSPECULARALPHA |
                              D3DPMISCCAPS_SEPARATEALPHABLEND | D3DPMISCCAPS_MRTINDEPENDENTBITDEPTHS |
                              D3DPMISCCAPS_MRTPOSTPIXELSHADERBLENDING | D3DPMISCCAPS_FOGVERTEXCLAMPED;
    caps->RasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX |
                       D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_MIPMAPLODBIAS | D3DPRASTERCAPS_FOGRANGE |
                       D3DPRASTERCAPS_ANISOTROPY | D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_ZFOG |
                       D3DPRASTERCAPS_COLORPERSPECTIVE | D3DPRASTERCAPS_SCISSORTEST |
                       D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS | D3DPRASTERCAPS_DEPTHBIAS |
                       D3DPRASTERCAPS_MULTISAMPLE_TOGGLE;
    caps->ZCmpCaps = caps->AlphaCmpCaps = 0xFF;
    caps->SrcBlendCaps = caps->DestBlendCaps = 0x3FFF;
    caps->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB |
                      D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGGOURAUD;
    caps->TextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA |
                        D3DPTEXTURECAPS_PROJECTED | D3DPTEXTURECAPS_CUBEMAP | D3DPTEXTURECAPS_VOLUMEMAP |
                        D3DPTEXTURECAPS_MIPMAP | D3DPTEXTURECAPS_MIPVOLUMEMAP | D3DPTEXTURECAPS_MIPCUBEMAP;
    const DWORD filters = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
                          D3DPTFILTERCAPS_MINFANISOTROPIC | D3DPTFILTERCAPS_MIPFPOINT |
                          D3DPTFILTERCAPS_MIPFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
                          D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC;
    caps->TextureFilterCaps = caps->CubeTextureFilterCaps = caps->VolumeTextureFilterCaps = filters;
    const DWORD address = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP |
                          D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV |
                          D3DPTADDRESSCAPS_MIRRORONCE;
    caps->TextureAddressCaps = caps->VolumeTextureAddressCaps = address;
    caps->LineCaps = D3DLINECAPS_TEXTURE | D3DLINECAPS_ZTEST | D3DLINECAPS_BLEND |
                     D3DLINECAPS_ALPHACMP | D3DLINECAPS_FOG | D3DLINECAPS_ANTIALIAS;
    caps->MaxTextureWidth = caps->MaxTextureHeight = 16384;
    caps->MaxVolumeExtent = 2048;
    caps->MaxTextureRepeat = 8192;
    caps->MaxTextureAspectRatio = 16384;
    caps->MaxAnisotropy = 16;
    caps->MaxVertexW = 1e10f;
    caps->GuardBandLeft = caps->GuardBandTop = -32768.0f;
    caps->GuardBandRight = caps->GuardBandBottom = 32768.0f;
    caps->StencilCaps = 0xFF;
    caps->FVFCaps = 8 | D3DFVFCAPS_PSIZE;
    caps->TextureOpCaps = 0x03FFFFFF;
    caps->MaxTextureBlendStages = caps->MaxSimultaneousTextures = 8;
    caps->VertexProcessingCaps = D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 |
                                 D3DVTXPCAPS_DIRECTIONALLIGHTS | D3DVTXPCAPS_POSITIONALLIGHTS |
                                 D3DVTXPCAPS_LOCALVIEWER | D3DVTXPCAPS_TWEENING |
                                 D3DVTXPCAPS_TEXGEN_SPHEREMAP;
    caps->MaxActiveLights = 8;
    caps->MaxUserClipPlanes = 6;
    caps->MaxVertexBlendMatrices = 4;
    caps->MaxVertexBlendMatrixIndex = 0;
    caps->MaxPointSize = 256.0f;
    caps->MaxPrimitiveCount = 0x00555555;
    caps->MaxVertexIndex = 0x00FFFFFF;
    caps->MaxStreams = 16;
    caps->MaxStreamStride = 508;
    caps->VertexShaderVersion = D3DVS_VERSION(3, 0);
    caps->MaxVertexShaderConst = 256;
    caps->PixelShaderVersion = D3DPS_VERSION(3, 0);
    caps->PixelShader1xMaxValue = 8.0f;
    caps->DevCaps2 = D3DDEVCAPS2_STREAMOFFSET | D3DDEVCAPS2_VERTEXELEMENTSCANSHARESTREAMOFFSET |
                     D3DDEVCAPS2_CAN_STRETCHRECT_FROM_TEXTURES;
    caps->MasterAdapterOrdinal = 0;
    caps->AdapterOrdinalInGroup = 0;
    caps->NumberOfAdaptersInGroup = 1;
    caps->DeclTypes = D3DDTCAPS_UBYTE4 | D3DDTCAPS_UBYTE4N | D3DDTCAPS_SHORT2N | D3DDTCAPS_SHORT4N |
                      D3DDTCAPS_USHORT2N | D3DDTCAPS_USHORT4N | D3DDTCAPS_UDEC3 | D3DDTCAPS_DEC3N |
                      D3DDTCAPS_FLOAT16_2 | D3DDTCAPS_FLOAT16_4;
    caps->NumSimultaneousRTs = 4;
    caps->StretchRectFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
                                  D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    caps->VS20Caps.Caps = D3DVS20CAPS_PREDICATION;
    caps->VS20Caps.DynamicFlowControlDepth = 24;
    caps->VS20Caps.NumTemps = 32;
    caps->VS20Caps.StaticFlowControlDepth = 4;
    caps->PS20Caps.Caps = D3DPS20CAPS_ARBITRARYSWIZZLE | D3DPS20CAPS_GRADIENTINSTRUCTIONS |
                          D3DPS20CAPS_PREDICATION | D3DPS20CAPS_NODEPENDENTREADLIMIT |
                          D3DPS20CAPS_NOTEXINSTRUCTIONLIMIT;
    caps->PS20Caps.DynamicFlowControlDepth = 24;
    caps->PS20Caps.NumTemps = 32;
    caps->PS20Caps.StaticFlowControlDepth = 4;
    caps->PS20Caps.NumInstructionSlots = 512;
    caps->VertexTextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
                                    D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    caps->MaxVShaderInstructionsExecuted = 0xFFFFFFFF;
    caps->MaxPShaderInstructionsExecuted = 0xFFFFFFFF;
    caps->MaxVertexShader30InstructionSlots = 32768;
    caps->MaxPixelShader30InstructionSlots = 32768;
}

class Direct3D;

// ------------------------------------------------------------------ draw state (M1.4, Bridge.h)

gfx::BlendFactor blendFactor(DWORD b)
{
    switch (b)
    {
    case D3DBLEND_ZERO: return gfx::BlendFactor::zero;
    case D3DBLEND_SRCCOLOR: return gfx::BlendFactor::srcColour;
    case D3DBLEND_INVSRCCOLOR: return gfx::BlendFactor::invSrcColour;
    case D3DBLEND_SRCALPHA: return gfx::BlendFactor::srcAlpha;
    case D3DBLEND_INVSRCALPHA: return gfx::BlendFactor::invSrcAlpha;
    case D3DBLEND_DESTALPHA: return gfx::BlendFactor::dstAlpha;
    case D3DBLEND_INVDESTALPHA: return gfx::BlendFactor::invDstAlpha;
    case D3DBLEND_DESTCOLOR: return gfx::BlendFactor::dstColour;
    case D3DBLEND_INVDESTCOLOR: return gfx::BlendFactor::invDstColour;
    case D3DBLEND_SRCALPHASAT: return gfx::BlendFactor::srcAlphaSaturate;
    case D3DBLEND_BLENDFACTOR: return gfx::BlendFactor::constant;
    case D3DBLEND_INVBLENDFACTOR: return gfx::BlendFactor::invConstant;
    default: return gfx::BlendFactor::one;  // D3DBLEND_ONE; BOTHSRCALPHA is handled by the caller
    }
}

gfx::BlendOp blendOp(DWORD op)
{
    switch (op)
    {
    case D3DBLENDOP_SUBTRACT: return gfx::BlendOp::subtract;
    case D3DBLENDOP_REVSUBTRACT: return gfx::BlendOp::reverseSubtract;
    case D3DBLENDOP_MIN: return gfx::BlendOp::min;
    case D3DBLENDOP_MAX: return gfx::BlendOp::max;
    default: return gfx::BlendOp::add;
    }
}

gfx::CompareOp compareOp(DWORD f)
{
    switch (f)
    {
    case D3DCMP_NEVER: return gfx::CompareOp::never;
    case D3DCMP_LESS: return gfx::CompareOp::less;
    case D3DCMP_EQUAL: return gfx::CompareOp::equal;
    case D3DCMP_LESSEQUAL: return gfx::CompareOp::lessEqual;
    case D3DCMP_GREATER: return gfx::CompareOp::greater;
    case D3DCMP_NOTEQUAL: return gfx::CompareOp::notEqual;
    case D3DCMP_GREATEREQUAL: return gfx::CompareOp::greaterEqual;
    default: return gfx::CompareOp::always;
    }
}

gfx::StencilOp stencilOp(DWORD op)
{
    switch (op)
    {
    case D3DSTENCILOP_ZERO: return gfx::StencilOp::zero;
    case D3DSTENCILOP_REPLACE: return gfx::StencilOp::replace;
    case D3DSTENCILOP_INCRSAT: return gfx::StencilOp::incrementClamp;
    case D3DSTENCILOP_DECRSAT: return gfx::StencilOp::decrementClamp;
    case D3DSTENCILOP_INVERT: return gfx::StencilOp::invert;
    case D3DSTENCILOP_INCR: return gfx::StencilOp::incrementWrap;
    case D3DSTENCILOP_DECR: return gfx::StencilOp::decrementWrap;
    default: return gfx::StencilOp::keep;
    }
}

gfx::Colour colourOf(DWORD c)
{
    return {((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, (c & 0xFF) / 255.0f, ((c >> 24) & 0xFF) / 255.0f};
}

// The render states a freshly created or reset D3D9 device has (the D3DRENDERSTATETYPE
// documentation), as far as draws and their pipelines read them.
void defaultRenderStates(DWORD* rs, bool autoDepth)
{
    std::memset(rs, 0, 256 * sizeof(DWORD));
    rs[D3DRS_ZENABLE] = autoDepth ? D3DZB_TRUE : D3DZB_FALSE;
    rs[D3DRS_FILLMODE] = D3DFILL_SOLID;
    rs[D3DRS_SHADEMODE] = D3DSHADE_GOURAUD;
    rs[D3DRS_ZWRITEENABLE] = TRUE;
    rs[D3DRS_LASTPIXEL] = TRUE;
    rs[D3DRS_SRCBLEND] = D3DBLEND_ONE;
    rs[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
    rs[D3DRS_CULLMODE] = D3DCULL_CCW;
    rs[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
    rs[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
    rs[D3DRS_STENCILFAIL] = rs[D3DRS_STENCILZFAIL] = rs[D3DRS_STENCILPASS] = D3DSTENCILOP_KEEP;
    rs[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
    rs[D3DRS_STENCILMASK] = rs[D3DRS_STENCILWRITEMASK] = 0xFFFFFFFF;
    rs[D3DRS_TEXTUREFACTOR] = 0xFFFFFFFF;
    rs[D3DRS_COLORWRITEENABLE] = rs[D3DRS_COLORWRITEENABLE1] = rs[D3DRS_COLORWRITEENABLE2] =
        rs[D3DRS_COLORWRITEENABLE3] = 0xF;
    rs[D3DRS_BLENDOP] = rs[D3DRS_BLENDOPALPHA] = D3DBLENDOP_ADD;
    rs[D3DRS_SRCBLENDALPHA] = D3DBLEND_ONE;
    rs[D3DRS_DESTBLENDALPHA] = D3DBLEND_ZERO;
    rs[D3DRS_CCW_STENCILFAIL] = rs[D3DRS_CCW_STENCILZFAIL] = rs[D3DRS_CCW_STENCILPASS] = D3DSTENCILOP_KEEP;
    rs[D3DRS_CCW_STENCILFUNC] = D3DCMP_ALWAYS;
    rs[D3DRS_BLENDFACTOR] = 0xFFFFFFFF;
    rs[D3DRS_POINTSIZE] = 0x3F800000;  // 1.0f
    rs[D3DRS_POINTSIZE_MAX] = 0x46800000;  // 16384.0f
    rs[D3DRS_POINTSCALE_A] = 0x3F800000;
    rs[D3DRS_MULTISAMPLEANTIALIAS] = TRUE;
    rs[D3DRS_MULTISAMPLEMASK] = 0xFFFFFFFF;
    rs[D3DRS_DEBUGMONITORTOKEN] = D3DDMT_ENABLE;
    rs[D3DRS_TWEENFACTOR] = 0;
    rs[D3DRS_COLORVERTEX] = TRUE;
    rs[D3DRS_LOCALVIEWER] = TRUE;
    rs[D3DRS_DIFFUSEMATERIALSOURCE] = D3DMCS_COLOR1;
    rs[D3DRS_SPECULARMATERIALSOURCE] = D3DMCS_COLOR2;
    rs[D3DRS_CLIPPING] = TRUE;
    rs[D3DRS_LIGHTING] = TRUE;
    rs[D3DRS_FOGSTART] = 0;
    rs[D3DRS_FOGEND] = 0x3F800000;
    rs[D3DRS_FOGDENSITY] = 0x3F800000;
    rs[D3DRS_MINTESSELLATIONLEVEL] = rs[D3DRS_MAXTESSELLATIONLEVEL] = 0x3F800000;
}

// ----------------------------------------------------------------------------------- device

// D3DPRESENT_INTERVAL_IMMEDIATE asks not to wait for vertical blank; every other interval waits.
gfx::PresentMode presentMode(const D3DPRESENT_PARAMETERS& params)
{
    return params.PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE ? gfx::PresentMode::immediate
                                                                         : gfx::PresentMode::vsync;
}

class SwapChain;

class Device final : public Gen_IDirect3DDevice9<Device>
{
public:
    Device(Direct3D* d3d, const D3DDEVICE_CREATION_PARAMETERS& creation,
           const D3DPRESENT_PARAMETERS& params, std::unique_ptr<gfx::Device> gfx);
    ~Device();

    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override { return D3D_OK; }
    UINT STDMETHODCALLTYPE GetAvailableTextureMem() override { return 0x7FF00000u; }
    HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D9** out) override;
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS9* caps) override
    {
        if (!caps)
            return D3DERR_INVALIDCALL;
        fillCaps(caps);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDisplayMode(UINT, D3DDISPLAYMODE* mode) override
    {
        if (!mode)
            return D3DERR_INVALIDCALL;
        desktopMode(mode);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        *out = creation_;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSwapChain(UINT index, IDirect3DSwapChain9** out) override;
    UINT STDMETHODCALLTYPE GetNumberOfSwapChains() override { return 1; }
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* params) override
    {
        if (!params)
            return D3DERR_INVALIDCALL;
        static Counter counter("IDirect3DDevice9::Reset", Kind::note);
        counter.hit();
        closePass();
        applyPresentParameters(*params);
        defaultRenderStates(renderStates_, params_.EnableAutoDepthStencil != FALSE);
        gfx_->setPresentMode(presentMode(*params));
        return D3D_OK;
    }
    // Ends the Vulkan frame and presents it (M1.2): what the frame's passes drew, so far the
    // clears. Draws through D3D9 are still skipped.
    HRESULT STDMETHODCALLTYPE Present(const RECT*, const RECT*, HWND, const RGNDATA*) override
    {
        static Counter counter("IDirect3DDevice9::Present (Vulkan frame)", Kind::note);
        counter.hit();
        if (census::enabled())
            census::present();
        closePass();
        flushAll();
        if (checkUploads_)
            verifyUploads();
        // Frame timing (BF2_REND_VK_TIMING) labels each frame with the input script's phase.
        char phase[128];
        gfx_->setTimingLabel(openbf2InputScriptPhase && openbf2InputScriptPhase(phase, sizeof(phase)) ? phase
                                                                                                       : nullptr);
        return gfx_->present() ? D3D_OK : D3DERR_DEVICELOST;
    }
    // BeginScene starts the Vulkan frame; EndScene ends its open pass. The frame itself ends at
    // Present, as D3D9 allows several scenes per frame.
    HRESULT STDMETHODCALLTYPE BeginScene() override
    {
        static Counter counter("IDirect3DDevice9::BeginScene (starts the Vulkan frame)", Kind::note);
        counter.hit();
        return gfx_->beginFrame() ? D3D_OK : D3DERR_DEVICELOST;
    }
    HRESULT STDMETHODCALLTYPE EndScene() override
    {
        static Counter counter("IDirect3DDevice9::EndScene (ends the open pass)", Kind::note);
        counter.hit();
        closePass();
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT swapChain, UINT index, D3DBACKBUFFER_TYPE,
                                            IDirect3DSurface9** out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        *out = nullptr;
        if (swapChain != 0 || index != 0)
            return D3DERR_INVALIDCALL;
        *out = backBuffer_;
        backBuffer_->AddRef();
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRasterStatus(UINT, D3DRASTER_STATUS* status) override
    {
        if (!status)
            return D3DERR_INVALIDCALL;
        status->InVBlank = FALSE;
        status->ScanLine = 0;
        return D3D_OK;
    }
    void STDMETHODCALLTYPE SetGammaRamp(UINT, DWORD, const D3DGAMMARAMP* ramp) override
    {
        if (ramp)
            gamma_ = *ramp;
    }
    void STDMETHODCALLTYPE GetGammaRamp(UINT, D3DGAMMARAMP* ramp) override
    {
        if (ramp)
            *ramp = gamma_;
    }

    HRESULT STDMETHODCALLTYPE CreateTexture(UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format,
                                            D3DPOOL pool, IDirect3DTexture9** out, HANDLE*) override
    {
        if (!out || !width || !height)
            return D3DERR_INVALIDCALL;
        if (usage & D3DUSAGE_AUTOGENMIPMAP)
            levels = 1;
        else if (levels == 0)
            levels = fullChain(width, height);
        Texture* texture = new Texture(info(usage, pool), format, width, height, levels);
        if (census::enabled())
            census::record("CreateTexture", resourceText("tex2D", format, usage, pool).c_str(),
                           chainBytes(format, width, height, 1, levels));
        attachMirror(texture->mirror(), gfx::TextureType::tex2D, format, width, height, 1, usage, pool);
        *out = texture;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateVolumeTexture(UINT width, UINT height, UINT depth, UINT levels, DWORD usage,
                                                  D3DFORMAT format, D3DPOOL pool,
                                                  IDirect3DVolumeTexture9** out, HANDLE*) override
    {
        if (!out || !width || !height || !depth)
            return D3DERR_INVALIDCALL;
        if (levels == 0)
            levels = fullChain(width, height, depth);
        VolumeTexture* texture = new VolumeTexture(info(usage, pool), format, width, height, depth, levels);
        if (census::enabled())
            census::record("CreateVolumeTexture", resourceText("volume", format, usage, pool).c_str(),
                           chainBytes(format, width, height, depth, levels));
        attachMirror(texture->mirror(), gfx::TextureType::tex3D, format, width, height, depth, usage, pool);
        *out = texture;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT edge, UINT levels, DWORD usage, D3DFORMAT format,
                                                D3DPOOL pool, IDirect3DCubeTexture9** out, HANDLE*) override
    {
        if (!out || !edge)
            return D3DERR_INVALIDCALL;
        if (usage & D3DUSAGE_AUTOGENMIPMAP)
            levels = 1;
        else if (levels == 0)
            levels = fullChain(edge, edge);
        CubeTexture* texture = new CubeTexture(info(usage, pool), format, edge, levels);
        if (census::enabled())
            census::record("CreateCubeTexture", resourceText("cube", format, usage, pool).c_str(),
                           6 * chainBytes(format, edge, edge, 1, levels));
        attachMirror(texture->mirror(), gfx::TextureType::cube, format, edge, edge, 1, usage, pool);
        *out = texture;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT length, DWORD usage, DWORD fvf, D3DPOOL pool,
                                                 IDirect3DVertexBuffer9** out, HANDLE*) override
    {
        if (!out || !length)
            return D3DERR_INVALIDCALL;
        *out = new VertexBuffer(info(usage, pool), length, fvf);
        if (census::enabled())
            census::record("CreateVertexBuffer", resourceText("vb", D3DFMT_UNKNOWN, usage, pool).c_str(), length);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool,
                                                IDirect3DIndexBuffer9** out, HANDLE*) override
    {
        if (!out || !length)
            return D3DERR_INVALIDCALL;
        *out = new IndexBuffer(info(usage, pool), length, format);
        if (census::enabled())
            census::record("CreateIndexBuffer", resourceText("ib", format, usage, pool).c_str(), length);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT width, UINT height, D3DFORMAT format,
                                                 D3DMULTISAMPLE_TYPE samples, DWORD, BOOL,
                                                 IDirect3DSurface9** out, HANDLE*) override
    {
        return createSurface(width, height, format, samples, D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT, out);
    }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(UINT width, UINT height, D3DFORMAT format,
                                                        D3DMULTISAMPLE_TYPE samples, DWORD, BOOL,
                                                        IDirect3DSurface9** out, HANDLE*) override
    {
        return createSurface(width, height, format, samples, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT, out);
    }
    HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurface(UINT width, UINT height, D3DFORMAT format,
                                                          D3DPOOL pool, IDirect3DSurface9** out, HANDLE*) override
    {
        return createSurface(width, height, format, D3DMULTISAMPLE_NONE, 0, pool, out);
    }
    HRESULT STDMETHODCALLTYPE GetRenderTargetData(IDirect3DSurface9* src, IDirect3DSurface9* dst) override
    {
        if (census::enabled())
            census::record("GetRenderTargetData", copyText(src, dst).c_str());
        return getRenderTargetData(src, dst);
    }

    HRESULT STDMETHODCALLTYPE SetRenderTarget(DWORD index, IDirect3DSurface9* surface) override
    {
        if (index >= 4 || (index == 0 && !surface))
            return D3DERR_INVALIDCALL;
        if (census::enabled())
            census::record(index == 0 ? "SetRenderTarget" : "SetRenderTarget (MRT)", surfaceText(surface).c_str());
        if (renderTargets_[index] != surface)
            closePass();
        rebind(renderTargets_[index], surface);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRenderTarget(DWORD index, IDirect3DSurface9** out) override
    {
        if (!out || index >= 4)
            return D3DERR_INVALIDCALL;
        return handOut(renderTargets_[index], out, D3DERR_NOTFOUND);
    }
    HRESULT STDMETHODCALLTYPE SetDepthStencilSurface(IDirect3DSurface9* surface) override
    {
        if (census::enabled())
            census::record("SetDepthStencilSurface", surfaceText(surface).c_str());
        if (depthStencil_ != surface)
            closePass();
        rebind(depthStencil_, surface);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface9** out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        return handOut(depthStencil_, out, D3DERR_NOTFOUND);
    }

    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m) override
    {
        if (!m)
            return D3DERR_INVALIDCALL;
        transforms_[static_cast<int>(state)] = *m;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE state, D3DMATRIX* m) override
    {
        if (!m)
            return D3DERR_INVALIDCALL;
        auto it = transforms_.find(static_cast<int>(state));
        if (it != transforms_.end())
            *m = it->second;
        else
        {
            std::memset(m, 0, sizeof(*m));
            m->_11 = m->_22 = m->_33 = m->_44 = 1.0f;
        }
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT9* viewport) override
    {
        if (!viewport)
            return D3DERR_INVALIDCALL;
        viewport_ = *viewport;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT9* viewport) override
    {
        if (!viewport)
            return D3DERR_INVALIDCALL;
        *viewport = viewport_;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL9* material) override
    {
        if (!material)
            return D3DERR_INVALIDCALL;
        material_ = *material;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL9* material) override
    {
        if (!material)
            return D3DERR_INVALIDCALL;
        *material = material_;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetLight(DWORD index, const D3DLIGHT9* light) override
    {
        if (!light)
            return D3DERR_INVALIDCALL;
        lights_[index] = *light;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLight(DWORD index, D3DLIGHT9* light) override
    {
        auto it = lights_.find(index);
        if (!light || it == lights_.end())
            return D3DERR_INVALIDCALL;
        *light = it->second;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD index, BOOL enable) override
    {
        lightEnabled_[index] = enable;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD index, BOOL* enable) override
    {
        if (!enable)
            return D3DERR_INVALIDCALL;
        auto it = lightEnabled_.find(index);
        *enable = it != lightEnabled_.end() ? it->second : FALSE;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD index, const float* plane) override
    {
        if (index >= 6 || !plane)
            return D3DERR_INVALIDCALL;
        std::memcpy(clipPlanes_[index], plane, sizeof(clipPlanes_[index]));
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD index, float* plane) override
    {
        if (index >= 6 || !plane)
            return D3DERR_INVALIDCALL;
        std::memcpy(plane, clipPlanes_[index], sizeof(clipPlanes_[index]));
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE state, DWORD value) override
    {
        if (static_cast<unsigned>(state) >= 256)
            return D3DERR_INVALIDCALL;
        renderStates_[state] = value;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE state, DWORD* value) override
    {
        if (!value || static_cast<unsigned>(state) >= 256)
            return D3DERR_INVALIDCALL;
        *value = renderStates_[state];
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTexture(DWORD stage, IDirect3DBaseTexture9** out) override
    {
        const int slot = samplerSlot(stage);
        if (!out || slot < 0)
            return D3DERR_INVALIDCALL;
        return handOut(textures_[slot], out, D3D_OK);
    }
    HRESULT STDMETHODCALLTYPE SetTexture(DWORD stage, IDirect3DBaseTexture9* texture) override
    {
        const int slot = samplerSlot(stage);
        if (slot < 0)
            return D3DERR_INVALIDCALL;
        if (texture && checkUploads_)
            countBinding(texture);
        rebind(textures_[slot], texture);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD* value) override
    {
        if (!value || stage >= 8 || static_cast<unsigned>(type) >= 33)
            return D3DERR_INVALIDCALL;
        *value = stageStates_[stage][type];
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD value) override
    {
        if (stage >= 8 || static_cast<unsigned>(type) >= 33)
            return D3DERR_INVALIDCALL;
        stageStates_[stage][type] = value;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD* value) override
    {
        const int slot = samplerSlot(sampler);
        if (!value || slot < 0 || static_cast<unsigned>(type) >= 14)
            return D3DERR_INVALIDCALL;
        *value = samplerStates_[slot][type];
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value) override
    {
        const int slot = samplerSlot(sampler);
        if (slot < 0 || static_cast<unsigned>(type) >= 14)
            return D3DERR_INVALIDCALL;
        samplerStates_[slot][type] = value;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE ValidateDevice(DWORD* passes) override
    {
        if (passes)
            *passes = 1;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetScissorRect(const RECT* rect) override
    {
        if (!rect)
            return D3DERR_INVALIDCALL;
        scissor_ = *rect;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetScissorRect(RECT* rect) override
    {
        if (!rect)
            return D3DERR_INVALIDCALL;
        *rect = scissor_;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSoftwareVertexProcessing(BOOL value) override
    {
        softwareVertexProcessing_ = value;
        return D3D_OK;
    }
    BOOL STDMETHODCALLTYPE GetSoftwareVertexProcessing() override { return softwareVertexProcessing_; }
    HRESULT STDMETHODCALLTYPE SetNPatchMode(float segments) override
    {
        nPatchMode_ = segments;
        return D3D_OK;
    }
    float STDMETHODCALLTYPE GetNPatchMode() override { return nPatchMode_; }

    HRESULT STDMETHODCALLTYPE CreateVertexDeclaration(const D3DVERTEXELEMENT9* elements,
                                                      IDirect3DVertexDeclaration9** out) override
    {
        if (!elements || !out)
            return D3DERR_INVALIDCALL;
        *out = new VertexDeclaration(this, elements);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVertexDeclaration(IDirect3DVertexDeclaration9* decl) override
    {
        rebind(vertexDeclaration_, decl);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVertexDeclaration(IDirect3DVertexDeclaration9** out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        return handOut(vertexDeclaration_, out, D3D_OK);
    }
    HRESULT STDMETHODCALLTYPE SetFVF(DWORD fvf) override
    {
        fvf_ = fvf;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFVF(DWORD* fvf) override
    {
        if (!fvf)
            return D3DERR_INVALIDCALL;
        *fvf = fvf_;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const DWORD* function, IDirect3DVertexShader9** out) override
    {
        if (!function || !out)
            return D3DERR_INVALIDCALL;
        *out = new VertexShader(this, function);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVertexShader(IDirect3DVertexShader9* shader) override
    {
        rebind(vertexShader_, shader);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVertexShader(IDirect3DVertexShader9** out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        return handOut(vertexShader_, out, D3D_OK);
    }
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const DWORD* function, IDirect3DPixelShader9** out) override
    {
        if (!function || !out)
            return D3DERR_INVALIDCALL;
        *out = new PixelShader(this, function);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetPixelShader(IDirect3DPixelShader9* shader) override
    {
        rebind(pixelShader_, shader);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelShader(IDirect3DPixelShader9** out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        return handOut(pixelShader_, out, D3D_OK);
    }

    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantF(UINT r, const float* v, UINT n) override
    {
        return setConstants(vsFloat_, 256 * 4, r * 4, v, n * 4);
    }
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantF(UINT r, float* v, UINT n) override
    {
        return getConstants(vsFloat_, 256 * 4, r * 4, v, n * 4);
    }
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantI(UINT r, const int* v, UINT n) override
    {
        return setConstants(vsInt_, 16 * 4, r * 4, v, n * 4);
    }
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantI(UINT r, int* v, UINT n) override
    {
        return getConstants(vsInt_, 16 * 4, r * 4, v, n * 4);
    }
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantB(UINT r, const BOOL* v, UINT n) override
    {
        return setConstants(vsBool_, 16, r, v, n);
    }
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantB(UINT r, BOOL* v, UINT n) override
    {
        return getConstants(vsBool_, 16, r, v, n);
    }
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantF(UINT r, const float* v, UINT n) override
    {
        return setConstants(psFloat_, 224 * 4, r * 4, v, n * 4);
    }
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantF(UINT r, float* v, UINT n) override
    {
        return getConstants(psFloat_, 224 * 4, r * 4, v, n * 4);
    }
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantI(UINT r, const int* v, UINT n) override
    {
        return setConstants(psInt_, 16 * 4, r * 4, v, n * 4);
    }
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantI(UINT r, int* v, UINT n) override
    {
        return getConstants(psInt_, 16 * 4, r * 4, v, n * 4);
    }
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantB(UINT r, const BOOL* v, UINT n) override
    {
        return setConstants(psBool_, 16, r, v, n);
    }
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantB(UINT r, BOOL* v, UINT n) override
    {
        return getConstants(psBool_, 16, r, v, n);
    }

    HRESULT STDMETHODCALLTYPE SetStreamSource(UINT stream, IDirect3DVertexBuffer9* buffer, UINT offset,
                                              UINT stride) override
    {
        if (stream >= 16)
            return D3DERR_INVALIDCALL;
        rebind(streams_[stream].buffer, buffer);
        streams_[stream].offset = offset;
        streams_[stream].stride = stride;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSource(UINT stream, IDirect3DVertexBuffer9** out, UINT* offset,
                                              UINT* stride) override
    {
        if (stream >= 16 || !out || !offset || !stride)
            return D3DERR_INVALIDCALL;
        *offset = streams_[stream].offset;
        *stride = streams_[stream].stride;
        return handOut(streams_[stream].buffer, out, D3D_OK);
    }
    HRESULT STDMETHODCALLTYPE SetStreamSourceFreq(UINT stream, UINT divider) override
    {
        if (stream >= 16)
            return D3DERR_INVALIDCALL;
        streams_[stream].frequency = divider;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSourceFreq(UINT stream, UINT* divider) override
    {
        if (stream >= 16 || !divider)
            return D3DERR_INVALIDCALL;
        *divider = streams_[stream].frequency;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE SetIndices(IDirect3DIndexBuffer9* buffer) override
    {
        rebind(indices_, buffer);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetIndices(IDirect3DIndexBuffer9** out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        return handOut(indices_, out, D3D_OK);
    }

    // Census (BF2_REND_VK_CENSUS, Census.h): the draw, clear and copy calls, recorded and then
    // skipped by the generated bodies.
    using Base = Gen_IDirect3DDevice9<Device>;
    HRESULT STDMETHODCALLTYPE Clear(DWORD n, const D3DRECT* rects, DWORD flags, D3DCOLOR colour, float z,
                                    DWORD stencil) override
    {
        if (census::enabled())
            census::record("Clear", drawTarget().c_str());
        return clear(n, rects, flags, colour, z, stencil);
    }
    HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT count) override
    {
        if (census::enabled())
            census::record("DrawPrimitive", drawTarget().c_str());
        return Base::DrawPrimitive(type, start, count);
    }
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT vertices,
                                                   UINT start, UINT count) override
    {
        if (census::enabled())
            census::record("DrawIndexedPrimitive", drawTarget().c_str());
        return Base::DrawIndexedPrimitive(type, base, minIndex, vertices, start, count);
    }
    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT count, const void* data,
                                              UINT stride) override
    {
        if (census::enabled())
            census::record("DrawPrimitiveUP", drawTarget().c_str());
        return Base::DrawPrimitiveUP(type, count, data, stride);
    }
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE type, UINT minIndex, UINT vertices,
                                                     UINT count, const void* indices, D3DFORMAT format,
                                                     const void* data, UINT stride) override
    {
        if (census::enabled())
            census::record("DrawIndexedPrimitiveUP", drawTarget().c_str());
        return Base::DrawIndexedPrimitiveUP(type, minIndex, vertices, count, indices, format, data, stride);
    }
    HRESULT STDMETHODCALLTYPE StretchRect(IDirect3DSurface9* src, const RECT* srcRect, IDirect3DSurface9* dst,
                                          const RECT* dstRect, D3DTEXTUREFILTERTYPE filter) override
    {
        if (census::enabled())
            census::record("StretchRect", copyText(src, dst).c_str());
        return stretchRect(src, srcRect, dst, dstRect, filter);
    }
    HRESULT STDMETHODCALLTYPE UpdateSurface(IDirect3DSurface9* src, const RECT* srcRect, IDirect3DSurface9* dst,
                                            const POINT* dstPoint) override
    {
        if (census::enabled())
            census::record("UpdateSurface", copyText(src, dst).c_str());
        return updateSurface(src, srcRect, dst, dstPoint);
    }
    HRESULT STDMETHODCALLTYPE UpdateTexture(IDirect3DBaseTexture9* src, IDirect3DBaseTexture9* dst) override
    {
        if (census::enabled())
            census::record("UpdateTexture", nullptr);
        return updateTexture(src, dst);
    }
    HRESULT STDMETHODCALLTYPE ColorFill(IDirect3DSurface9* dst, const RECT* rect, D3DCOLOR colour) override
    {
        if (census::enabled())
            census::record("ColorFill", surfaceText(dst).c_str());
        return Base::ColorFill(dst, rect, colour);
    }

    HRESULT STDMETHODCALLTYPE CreateQuery(D3DQUERYTYPE type, IDirect3DQuery9** out) override
    {
        if (!out)
            return D3D_OK;   // a support check
        *out = new Query(this, type);
        return D3D_OK;
    }

    const D3DPRESENT_PARAMETERS& presentParameters() const { return params_; }

private:
    struct Stream
    {
        IDirect3DVertexBuffer9* buffer = nullptr;
        UINT offset = 0, stride = 0, frequency = 1;
    };

    ResourceInfo info(DWORD usage, D3DPOOL pool)
    {
        ResourceInfo r;
        r.device = this;
        r.usage = usage;
        r.pool = pool;
        return r;
    }

    HRESULT createSurface(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE samples,
                          DWORD usage, D3DPOOL pool, IDirect3DSurface9** out)
    {
        if (!out || !width || !height)
            return D3DERR_INVALIDCALL;
        Image image;
        image.format = format;
        image.width = width;
        image.height = height;
        Surface* surface = new Surface(info(usage, pool), image, samples);
        if (usage & D3DUSAGE_DEPTHSTENCIL)
            attachDepthTexture(surface);
        else if (usage & D3DUSAGE_RENDERTARGET)
            attachTargetTexture(surface);
        *out = surface;
        return D3D_OK;
    }

    // The graphics format for a D3D9 depth format, or undefined. The 24-bit depth formats take
    // D24S8 where the GPU has it and D32FS8 otherwise.
    gfx::Format depthFormat(D3DFORMAT format) const
    {
        switch (static_cast<int>(format))
        {
        case D3DFMT_D16: case D3DFMT_D16_LOCKABLE:
            return gfx::Format::d16Unorm;
        case D3DFMT_D32: case D3DFMT_D32F_LOCKABLE:
            return gfx::Format::d32Float;
        case D3DFMT_D24S8: case D3DFMT_D24X8: case D3DFMT_D24X4S4: case D3DFMT_D24FS8: case D3DFMT_D15S1:
            return gfx_->supports(gfx::Format::d24UnormS8, gfx::TextureUsage::depthTarget) ? gfx::Format::d24UnormS8
                                                                                          : gfx::Format::d32FloatS8;
        default:
            return gfx::Format::undefined;
        }
    }

    // Gives a depth surface its GPU texture, so passes can depth-test and stencil into it.
    void attachDepthTexture(Surface* surface)
    {
        const Image& image = surface->image();
        const gfx::Format format = depthFormat(image.format);
        if (format == gfx::Format::undefined)
        {
            static Counter counter("depth surface of a format without a GPU format (no GPU texture)", Kind::skip);
            counter.hit();
            return;
        }
        gfx::TextureDesc desc;
        desc.format = format;
        desc.usage = gfx::TextureUsage::depthTarget;
        desc.width = image.width;
        desc.height = image.height;
        desc.name = "D3D9 depth surface";
        const gfx::Texture texture = gfx_->createTexture(desc);
        if (!texture)
            return;  // logged by the graphics layer
        surface->setGpu(texture);
        gpuSurfaces_.insert(surface);
    }

    // Gives a render target made on its own (CreateRenderTarget) its GPU texture, so passes can
    // draw into it and copies and readbacks can reach it. Multisampled targets get one sample.
    void attachTargetTexture(Surface* surface)
    {
        const Image& image = surface->image();
        gfx::TextureDesc desc;
        gfx::Swizzle unused;
        if (!gpuFormat(image.format, desc.format, unused))
        {
            noteUnmapped(image.format, "render target");
            return;
        }
        desc.usage = gfx::TextureUsage::colorTarget | gfx::TextureUsage::sampled | gfx::TextureUsage::copySource;
        desc.width = image.width;
        desc.height = image.height;
        desc.name = "D3D9 render target";
        const gfx::Texture texture = gfx_->createTexture(desc);
        if (!texture)
            return;  // logged by the graphics layer
        surface->setGpu(texture);
        gpuSurfaces_.insert(surface);
    }

    // Logs the first texture or target of each format that has no GPU format; it stays on the CPU.
    void noteUnmapped(D3DFORMAT format, const char* what)
    {
        const std::string name = formatName(format);
        if (unmappedLogged_.insert(name).second)
        {
            std::fprintf(stderr, "[rend-vk] D3D9 off: %s of format %s has no GPU format (stays on the CPU)\n", what,
                         name.c_str());
            std::fflush(stderr);
        }
    }

    // Gives a texture's mirror its GPU texture (M1.3), for the default and managed pools and
    // formats with a GPU format. Render-target textures can also be drawn into.
    void attachMirror(Mirror& mirror, gfx::TextureType type, D3DFORMAT format, unsigned width, unsigned height,
                      unsigned depth, DWORD usage, D3DPOOL pool)
    {
        mirror.device = this;
        mirror.target = (usage & D3DUSAGE_RENDERTARGET) != 0;
        FormatStats& stats = formatStats_[formatName(format) + (type == gfx::TextureType::cube   ? " cube"
                                                                 : type == gfx::TextureType::tex3D ? " volume"
                                                                                                   : "")];
        ++stats.created;
        if (pool == D3DPOOL_SYSTEMMEM || pool == D3DPOOL_SCRATCH)
        {
            ++stats.cpu;
            return;
        }
        gfx::TextureDesc desc;
        if ((usage & D3DUSAGE_DEPTHSTENCIL) || !gpuFormat(format, desc.format, desc.swizzle))
        {
            noteUnmapped(format, (usage & D3DUSAGE_DEPTHSTENCIL) ? "depth texture" : "texture");
            ++stats.unmapped;
            return;
        }
        desc.type = type;
        desc.width = width;
        desc.height = height;
        desc.depth = depth;
        desc.mipLevels = mirror.levels;
        desc.layers = type == gfx::TextureType::cube ? 6 : 1;
        desc.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::copySource |
                     (mirror.target ? gfx::TextureUsage::colorTarget : gfx::TextureUsage::none);
        desc.name = mirror.target ? "D3D9 render-target texture" : "D3D9 texture";
        mirror.gpu = gfx_->createTexture(desc);
        if (!mirror.gpu)
        {
            ++stats.failed;  // logged by the graphics layer
            return;
        }
        ++stats.gpu;
        mirrors_.insert(&mirror);
    }

    // The stand-in texture's mirror; null for a null pointer.
    static Mirror* mirrorOf(IDirect3DBaseTexture9* texture)
    {
        if (!texture)
            return nullptr;
        switch (texture->GetType())
        {
        case D3DRTYPE_TEXTURE:
            return &static_cast<Texture*>(static_cast<IDirect3DTexture9*>(texture))->mirror();
        case D3DRTYPE_CUBETEXTURE:
            return &static_cast<CubeTexture*>(static_cast<IDirect3DCubeTexture9*>(texture))->mirror();
        case D3DRTYPE_VOLUMETEXTURE:
            return &static_cast<VolumeTexture*>(static_cast<IDirect3DVolumeTexture9*>(texture))->mirror();
        default:
            return nullptr;
        }
    }

    // Uploads the mirror's changed images. Images never written are left as they are.
    void flush(Mirror& m)
    {
        if (!m.anyDirty)
            return;
        m.anyDirty = false;
        dirtyMirrors_.erase(&m);
        for (unsigned i = 0; i < m.images.size(); ++i)
        {
            if (!m.dirty[i])
                continue;
            m.dirty[i] = 0;
            Image& image = *m.images[i];
            if (!m.gpu || image.bytes.empty())
                continue;
            if (gfx_->upload(m.gpu, i % m.levels, i / m.levels, image.bytes.data(), image.pitch()))
            {
                ++uploads_;
                uploadBytes_ += image.bytes.size();
                if (checkUploads_)
                    pendingChecks_.push_back(PendingCheck{&m, i});
            }
        }
    }

    void flushAll()
    {
        while (!dirtyMirrors_.empty())
            flush(**dirtyMirrors_.begin());
    }

    // A surface's place on the GPU: the swapchain image for the back buffer, a target's or depth
    // surface's own texture, or one image of a texture's mirror.
    struct GpuSurface
    {
        gfx::Texture texture;
        bool swapchain = false;
        unsigned mip = 0, layer = 0;
        Mirror* mirror = nullptr;
        unsigned width = 0, height = 0;
    };
    bool gpuSurface(IDirect3DSurface9* p, GpuSurface& out)
    {
        if (!p)
            return false;
        const Surface* s = static_cast<const Surface*>(p);
        out = GpuSurface();
        out.width = s->image().width;
        out.height = s->image().height;
        if (internal(p))
        {
            out.swapchain = true;
            return true;
        }
        if (s->gpu())
        {
            out.texture = s->gpu();
            return true;
        }
        Mirror* m = s->mirror();
        if (!m || !m->gpu)
            return false;
        out.texture = m->gpu;
        out.mip = s->mirrorIndex() % m->levels;
        out.layer = s->mirrorIndex() / m->levels;
        out.mirror = m;
        return true;
    }

    // A readback or check buffer at least `size` bytes large.
    bool ensureBuffer(gfx::Buffer& buffer, uint64_t& capacity, uint64_t size, const char* name)
    {
        if (buffer && capacity >= size)
            return true;
        gfx_->destroy(buffer);
        gfx::BufferDesc desc;
        desc.size = size;
        desc.memory = gfx::Memory::readback;
        desc.name = name;
        buffer = gfx_->createBuffer(desc);
        capacity = buffer ? size : 0;
        return static_cast<bool>(buffer);
    }

    // Reads a GPU surface back into `dst`, waiting for the GPU: the swapchain image into a 32-bit
    // image (as much of it as both cover), a texture image into one of the same format and size.
    // Leaves `dst` as it is if there is nothing to read.
    bool readBack(const GpuSurface& src, Image& dst)
    {
        closePass();
        gfx::CommandList* cmd = gfx_->beginFrame();
        if (!cmd)
            return false;
        uint32_t w = src.width, h = src.height;
        if (src.swapchain)
        {
            gfx_->swapchainExtent(w, h);
            if (!w || !h || formatInfo(dst.format).blockBytes != 4)
                return false;
        }
        const uint64_t size = src.swapchain ? uint64_t(w) * h * 4 : dst.size();
        if (!ensureBuffer(readback_, readbackSize_, size, "D3D9 readback"))
            return false;
        const bool copied = src.swapchain ? cmd->copySwapchainToBuffer(readback_)
                                          : cmd->copyToBuffer(src.texture, src.mip, src.layer, readback_);
        if (!copied || !gfx_->finish())
            return false;
        const unsigned char* bytes = static_cast<const unsigned char*>(gfx_->mapped(readback_));
        if (!src.swapchain)
        {
            std::memcpy(dst.data(), bytes, dst.size());  // both tightly packed
            return true;
        }
        // X8R8G8B8 and A8R8G8B8 are bytes B, G, R, A, as bgra8Unorm; rgba8Unorm swaps red and blue.
        const bool swap = gfx_->swapchainFormat() == gfx::Format::rgba8Unorm;
        unsigned char* out = dst.data();
        const unsigned rows = std::min(dst.height, h), cols = std::min(dst.width, w);
        for (unsigned y = 0; y < rows; ++y)
        {
            const unsigned char* s = bytes + std::size_t(y) * w * 4;
            unsigned char* d = out + std::size_t(y) * dst.pitch();
            for (unsigned x = 0; x < cols; ++x, s += 4, d += 4)
            {
                d[0] = swap ? s[2] : s[0];
                d[1] = s[1];
                d[2] = swap ? s[0] : s[2];
                d[3] = s[3];
            }
        }
        return true;
    }

    // IDirect3DDevice9::GetRenderTargetData: a GPU readback into a surface of the same size
    // (and, except from the back buffer, the same format).
    HRESULT getRenderTargetData(IDirect3DSurface9* src, IDirect3DSurface9* dst)
    {
        if (!src || !dst || internal(dst))
            return D3DERR_INVALIDCALL;
        Surface* to = static_cast<Surface*>(dst);
        const Surface* from = static_cast<const Surface*>(src);
        GpuSurface g;
        if ((from->usage() & D3DUSAGE_DEPTHSTENCIL) || !gpuSurface(src, g))
        {
            static Counter counter("IDirect3DDevice9::GetRenderTargetData from a surface without a GPU texture "
                                   "(nothing copied)", Kind::skip);
            counter.hit();
            return D3D_OK;
        }
        const Image& a = from->image();
        Image& b = to->image();
        if (a.width != b.width || a.height != b.height || (!g.swapchain && a.format != b.format))
            return D3DERR_INVALIDCALL;
        static Counter counter("IDirect3DDevice9::GetRenderTargetData (GPU readback)", Kind::note);
        counter.hit();
        readBack(g, b);
        return D3D_OK;
    }

    // IDirect3DDevice9::StretchRect between two surfaces on the GPU, as a blit.
    HRESULT stretchRect(IDirect3DSurface9* src, const RECT* srcRect, IDirect3DSurface9* dst, const RECT* dstRect,
                        D3DTEXTUREFILTERTYPE filter)
    {
        if (!src || !dst)
            return D3DERR_INVALIDCALL;
        if ((static_cast<const Surface*>(src)->usage() | static_cast<const Surface*>(dst)->usage()) &
            D3DUSAGE_DEPTHSTENCIL)
        {
            static Counter counter("IDirect3DDevice9::StretchRect of depth surfaces (nothing copied)", Kind::skip);
            counter.hit();
            return D3D_OK;
        }
        GpuSurface a, b;
        if (!gpuSurface(src, a) || !gpuSurface(dst, b))
        {
            static Counter counter("IDirect3DDevice9::StretchRect with a surface without a GPU texture "
                                   "(nothing copied)", Kind::skip);
            counter.hit();
            return D3D_OK;
        }
        closePass();
        if (a.mirror)
            flush(*a.mirror);
        if (b.mirror)
            flush(*b.mirror);  // a pending upload would overwrite the copy
        gfx::CommandList* cmd = gfx_->beginFrame();
        if (!cmd)
            return D3DERR_DEVICELOST;
        auto region = [](const GpuSurface& g, const RECT* r) {
            gfx::BlitRegion out;
            out.texture = g.texture;
            out.swapchain = g.swapchain;
            out.mip = g.mip;
            out.layer = g.layer;
            out.rect = r ? gfx::Rect{r->left, r->top, static_cast<uint32_t>(std::max<LONG>(r->right - r->left, 0)),
                                     static_cast<uint32_t>(std::max<LONG>(r->bottom - r->top, 0))}
                         : gfx::Rect{0, 0, g.width, g.height};
            return out;
        };
        static Counter counter("IDirect3DDevice9::StretchRect (GPU blit)", Kind::note);
        counter.hit();
        if (!cmd->blit(region(a, srcRect), region(b, dstRect),
                       filter == D3DTEXF_LINEAR ? gfx::Filter::linear : gfx::Filter::nearest))
        {
            static Counter failed("IDirect3DDevice9::StretchRect the GPU did not blit (nothing copied)", Kind::skip);
            failed.hit();
        }
        return D3D_OK;
    }

    // IDirect3DDevice9::UpdateSurface: a CPU copy between surfaces of one format, then an upload of
    // the destination.
    HRESULT updateSurface(IDirect3DSurface9* src, const RECT* srcRect, IDirect3DSurface9* dst, const POINT* dstPoint)
    {
        if (!src || !dst || internal(src) || internal(dst))
            return D3DERR_INVALIDCALL;
        Surface* from = static_cast<Surface*>(src);
        Surface* to = static_cast<Surface*>(dst);
        Image& a = from->image();
        Image& b = to->image();
        if (a.format != b.format || (to->usage() & D3DUSAGE_DEPTHSTENCIL))
            return D3DERR_INVALIDCALL;
        const RECT r = srcRect ? *srcRect : RECT{0, 0, static_cast<LONG>(a.width), static_cast<LONG>(a.height)};
        const POINT p = dstPoint ? *dstPoint : POINT{0, 0};
        if (r.left < 0 || r.top < 0 || r.right <= r.left || r.bottom <= r.top || r.right > LONG(a.width) ||
            r.bottom > LONG(a.height) || p.x < 0 || p.y < 0 || p.x + (r.right - r.left) > LONG(b.width) ||
            p.y + (r.bottom - r.top) > LONG(b.height))
            return D3DERR_INVALIDCALL;
        const FormatInfo f = formatInfo(a.format);
        if (f.blockBytes == 0)
            return D3DERR_INVALIDCALL;
        const unsigned blocksWide = (unsigned(r.right - r.left) + f.blockDim - 1) / f.blockDim;
        const unsigned blocksHigh = (unsigned(r.bottom - r.top) + f.blockDim - 1) / f.blockDim;
        const unsigned char* in = a.data();
        unsigned char* out = b.data();
        for (unsigned row = 0; row < blocksHigh; ++row)
            std::memcpy(out + b.offset(unsigned(p.x), unsigned(p.y) + row * f.blockDim),
                        in + a.offset(unsigned(r.left), unsigned(r.top) + row * f.blockDim),
                        std::size_t(blocksWide) * f.blockBytes);
        static Counter counter("IDirect3DDevice9::UpdateSurface (CPU copy, then uploaded)", Kind::note);
        counter.hit();
        if (Mirror* m = to->mirror())
            m->markDirty(to->mirrorIndex());
        else if (to->gpu())
            gfx_->upload(to->gpu(), 0, 0, b.data(), b.pitch());
        return D3D_OK;
    }

    // IDirect3DDevice9::UpdateTexture: each destination level from the source level of its size,
    // copied on the CPU and then uploaded.
    HRESULT updateTexture(IDirect3DBaseTexture9* src, IDirect3DBaseTexture9* dst)
    {
        Mirror* a = mirrorOf(src);
        Mirror* b = mirrorOf(dst);
        if (!a || !b || src->GetType() != dst->GetType() || a->images.size() / a->levels != b->images.size() / b->levels)
            return D3DERR_INVALIDCALL;
        const unsigned layers = static_cast<unsigned>(b->images.size() / b->levels);
        for (unsigned l = 0; l < b->levels; ++l)
        {
            const Image& want = *b->images[l];
            unsigned k = 0;
            while (k < a->levels && (a->images[k]->width != want.width || a->images[k]->height != want.height ||
                                     a->images[k]->depth != want.depth))
                ++k;
            if (k == a->levels || a->images[k]->format != want.format)
                return D3DERR_INVALIDCALL;
            for (unsigned layer = 0; layer < layers; ++layer)
            {
                Image& from = *a->images[layer * a->levels + k];
                Image& to = *b->images[layer * b->levels + l];
                std::memcpy(to.data(), from.data(), to.size());
                b->markDirty(layer * b->levels + l);
            }
        }
        static Counter counter("IDirect3DDevice9::UpdateTexture (CPU copy, then uploaded)", Kind::note);
        counter.hit();
        return D3D_OK;
    }

    // BF2_REND_VK_TEXTURE_CHECK=1: reads every uploaded image back from the GPU before the present
    // and compares it with the CPU image, up to 64 MB per present; the rest waits for the next one.
    void verifyUploads()
    {
        if (pendingChecks_.empty())
            return;
        gfx::CommandList* cmd = gfx_->beginFrame();
        if (!cmd)
            return;
        constexpr uint64_t kLimit = 64ull << 20;
        struct Item
        {
            PendingCheck check;
            uint64_t offset;
        };
        std::vector<Item> batch;
        uint64_t total = 0;
        while (!pendingChecks_.empty())
        {
            const PendingCheck c = pendingChecks_.front();
            const uint64_t size = c.mirror->images[c.index]->size();
            if (!batch.empty() && total + size > kLimit)
                break;
            pendingChecks_.pop_front();
            batch.push_back(Item{c, total});
            total = (total + size + 15) & ~uint64_t(15);
        }
        if (!ensureBuffer(checkBuffer_, checkBufferSize_, total, "D3D9 upload readback"))
            return;
        for (const Item& item : batch)
            cmd->copyToBuffer(item.check.mirror->gpu, item.check.index % item.check.mirror->levels,
                              item.check.index / item.check.mirror->levels, checkBuffer_, item.offset);
        if (!gfx_->finish())
            return;
        const unsigned char* bytes = static_cast<const unsigned char*>(gfx_->mapped(checkBuffer_));
        for (const Item& item : batch)
        {
            const Image& image = *item.check.mirror->images[item.check.index];
            ++checked_;
            const unsigned char* got = bytes + item.offset;
            if (std::memcmp(got, image.bytes.data(), image.bytes.size()) == 0)
                continue;
            if (++mismatched_ <= 8)
            {
                std::size_t at = 0;
                while (got[at] == image.bytes[at])
                    ++at;
                std::fprintf(stderr,
                             "[rend-vk] D3D9 off: upload readback: %s %ux%ux%u mip %u layer %u differs from its upload "
                             "at byte %zu\n",
                             formatName(image.format).c_str(), image.width, image.height, image.depth,
                             item.check.index % item.check.mirror->levels,
                             item.check.index / item.check.mirror->levels, at);
                std::fflush(stderr);
            }
        }
    }

    // BF2_REND_VK_TEXTURE_CHECK=1: counts texture bindings by whether the texture has a GPU copy.
    void countBinding(IDirect3DBaseTexture9* texture)
    {
        Mirror* m = mirrorOf(texture);
        if (m && m->gpu)
        {
            ++bindsGpu_;
            return;
        }
        ++bindsCpu_;
        if (m && !m->images.empty())
            cpuBound_.insert(formatName(m->images[0]->format));
    }

public:
    // Called from ~Surface: destroys the surface's GPU texture while the graphics device lives.
    void releaseSurface(Surface* surface)
    {
        if (gpuSurfaces_.erase(surface))
        {
            if (passDepth_ == surface || passTarget_ == surface)
                closePass();
            gfx_->destroy(surface->gpu());
            surface->setGpu(gfx::Texture());
        }
    }

    // Called from ~Texture and the other textures: destroys the mirror's GPU texture.
    void releaseMirror(Mirror* m)
    {
        if (passOpen_ && passColour_.index == m->gpu.index && passColour_.generation == m->gpu.generation)
            closePass();
        mirrors_.erase(m);
        dirtyMirrors_.erase(m);
        for (auto it = pendingChecks_.begin(); it != pendingChecks_.end();)
            it = it->mirror == m ? pendingChecks_.erase(it) : it + 1;
        gfx_->destroy(m->gpu);
        m->gpu = gfx::Texture();
    }

    void mirrorDirty(Mirror* m) { dirtyMirrors_.insert(m); }

    // Called before a surface is locked. Locking the back buffer (screenshots, the capture hook)
    // reads the frame drawn so far back from the swapchain image, and locking a render target
    // reads its GPU texture back, both waiting for the GPU. Before anything was drawn into the
    // swapchain this frame, the back buffer's CPU image is left as it is.
    void lockingSurface(Surface* surface)
    {
        const bool backBuffer = internal(static_cast<IDirect3DSurface9*>(surface));
        if (!backBuffer && (!(surface->usage() & D3DUSAGE_RENDERTARGET) || (surface->usage() & D3DUSAGE_DEPTHSTENCIL)))
            return;
        GpuSurface g;
        if (!gpuSurface(static_cast<IDirect3DSurface9*>(surface), g))
            return;
        if (backBuffer)
        {
            static Counter counter("back buffer locked (swapchain image read back)", Kind::note);
            counter.hit();
        }
        else
        {
            static Counter counter("render target locked (read back)", Kind::note);
            counter.hit();
        }
        readBack(g, surface->image());
    }

    // bridge::texture (Bridge.h), given the stand-in's texture.
    gfx::Texture bridgeTexture(IDirect3DBaseTexture9* texture)
    {
        Mirror* m = mirrorOf(texture);
        if (!m || !m->gpu)
        {
            static Counter counter("rendvk::bridge::texture of a texture without a GPU copy", Kind::skip);
            counter.hit();
            return gfx::Texture();
        }
        flush(*m);
        return m->gpu;
    }

    // bridge::pass (Bridge.h).
    gfx::CommandList* bridgePass(bridge::DrawState* state)
    {
        gfx::CommandList* cmd = openPass(nullptr);
        if (!cmd)
            return nullptr;
        if (state)
            drawState(*state);
        gfx::Viewport v;
        v.x = static_cast<float>(viewport_.X);
        v.y = static_cast<float>(viewport_.Y);
        v.width = static_cast<float>(viewport_.Width);
        v.height = static_cast<float>(viewport_.Height);
        v.minDepth = viewport_.MinZ;
        v.maxDepth = viewport_.MaxZ;
        cmd->setViewport(v);
        uint32_t w = 0, h = 0;
        cmd->renderArea(w, h);
        gfx::Rect scissor{0, 0, w, h};
        if (renderStates_[D3DRS_SCISSORTESTENABLE])
            scissor = gfx::Rect{scissor_.left, scissor_.top, static_cast<uint32_t>(std::max<LONG>(scissor_.right - scissor_.left, 0)),
                                static_cast<uint32_t>(std::max<LONG>(scissor_.bottom - scissor_.top, 0))};
        cmd->setScissor(scissor);
        return cmd;
    }

    gfx::Device* graphics() { return gfx_.get(); }

    // bridge::endPass (Bridge.h).
    void bridgeEndPass() { closePass(); }

    // bridge::backBufferFormats.
    void backBufferFormats(gfx::Format& colour, gfx::Format& depth)
    {
        colour = gfx_->swapchainFormat();
        depth = params_.EnableAutoDepthStencil ? depthFormat(params_.AutoDepthStencilFormat) : gfx::Format::undefined;
    }

    // The D3D9 draw state for bridge::pass, for the pass openPass has open.
    void drawState(bridge::DrawState& out)
    {
        const DWORD* rs = renderStates_;
        out = bridge::DrawState();
        gfx::BlendState& b = out.blend;
        b.writeMask = static_cast<uint8_t>(rs[D3DRS_COLORWRITEENABLE] & 0xF);
        if (rs[D3DRS_ALPHABLENDENABLE])
        {
            b.enable = true;
            DWORD src = rs[D3DRS_SRCBLEND], dst = rs[D3DRS_DESTBLEND];
            if (src == D3DBLEND_BOTHSRCALPHA)
            {
                src = D3DBLEND_SRCALPHA;
                dst = D3DBLEND_INVSRCALPHA;
            }
            else if (src == D3DBLEND_BOTHINVSRCALPHA)
            {
                src = D3DBLEND_INVSRCALPHA;
                dst = D3DBLEND_SRCALPHA;
            }
            b.srcColour = blendFactor(src);
            b.dstColour = blendFactor(dst);
            b.colourOp = blendOp(rs[D3DRS_BLENDOP]);
            if (rs[D3DRS_SEPARATEALPHABLENDENABLE])
            {
                b.srcAlpha = blendFactor(rs[D3DRS_SRCBLENDALPHA]);
                b.dstAlpha = blendFactor(rs[D3DRS_DESTBLENDALPHA]);
                b.alphaOp = blendOp(rs[D3DRS_BLENDOPALPHA]);
            }
            else
            {
                b.srcAlpha = b.srcColour;
                b.dstAlpha = b.dstColour;
                b.alphaOp = b.colourOp;
            }
            out.blendConstant = colourOf(rs[D3DRS_BLENDFACTOR]);
        }

        out.colourFormat = passColourFormat_;
        out.depthFormat = passDepthFormat_;
        if (passDepthFormat_ != gfx::Format::undefined)
        {
            gfx::DepthStencilState& ds = out.depthStencil;
            // A test that always passes and writes nothing is no test.
            if (rs[D3DRS_ZENABLE] && (rs[D3DRS_ZWRITEENABLE] || rs[D3DRS_ZFUNC] != D3DCMP_ALWAYS))
            {
                ds.depthTest = true;
                ds.depthWrite = rs[D3DRS_ZWRITEENABLE] != 0;
                ds.depthCompare = compareOp(rs[D3DRS_ZFUNC]);
            }
            const bool hasStencil = passDepthFormat_ == gfx::Format::d24UnormS8 ||
                                    passDepthFormat_ == gfx::Format::d32FloatS8;
            if (hasStencil && rs[D3DRS_STENCILENABLE])
            {
                ds.stencilTest = true;
                ds.front = gfx::StencilFace{stencilOp(rs[D3DRS_STENCILFAIL]), stencilOp(rs[D3DRS_STENCILZFAIL]),
                                            stencilOp(rs[D3DRS_STENCILPASS]), compareOp(rs[D3DRS_STENCILFUNC])};
                ds.back = rs[D3DRS_TWOSIDEDSTENCILMODE]
                              ? gfx::StencilFace{stencilOp(rs[D3DRS_CCW_STENCILFAIL]),
                                                 stencilOp(rs[D3DRS_CCW_STENCILZFAIL]),
                                                 stencilOp(rs[D3DRS_CCW_STENCILPASS]),
                                                 compareOp(rs[D3DRS_CCW_STENCILFUNC])}
                              : ds.front;
                out.stencilRef = static_cast<uint8_t>(rs[D3DRS_STENCILREF]);
                out.stencilReadMask = static_cast<uint8_t>(rs[D3DRS_STENCILMASK]);
                out.stencilWriteMask = static_cast<uint8_t>(rs[D3DRS_STENCILWRITEMASK]);
            }
        }

        // D3D9 culls in screen space with clockwise front faces, as the graphics layer does.
        switch (rs[D3DRS_CULLMODE])
        {
        case D3DCULL_CW: out.cull = gfx::CullMode::front; break;
        case D3DCULL_CCW: out.cull = gfx::CullMode::back; break;
        default: out.cull = gfx::CullMode::none; break;
        }
        if (rs[D3DRS_ALPHATESTENABLE] && rs[D3DRS_ALPHAFUNC] != D3DCMP_ALWAYS)
        {
            out.alphaTest = true;
            out.alphaCompare = compareOp(rs[D3DRS_ALPHAFUNC]);
            out.alphaRef = static_cast<uint8_t>(rs[D3DRS_ALPHAREF]);
        }
        out.viewportWidth = viewport_.Width;
        out.viewportHeight = viewport_.Height;
    }

private:
    // Ends the open pass, if any. Called whenever the targets it was begun on change, at
    // EndScene, Present and Reset, and before copies that read or write targets.
    void closePass()
    {
        if (!passOpen_)
            return;
        if (gfx::CommandList* cmd = gfx_->beginFrame())
            cmd->endPass();
        passOpen_ = false;
        passTarget_ = nullptr;
        passDepth_ = nullptr;
        passColour_ = gfx::Texture();
    }

    // A clear request for openPass: clears the pass's attachments with its load operations.
    struct ClearRequest
    {
        bool colour, depth, stencil;
        gfx::Colour colourValue;
        float depthValue;
        uint8_t stencilValue;
    };

    // The frame's command list with a pass open on render target 0 and the depth surface bound
    // now; begins the frame and the pass as needed. A pass begun for `clear` clears with its load
    // operations. Returns null, logging once per reason, if render target 0 has no GPU texture.
    gfx::CommandList* openPass(const ClearRequest* clear)
    {
        gfx::CommandList* cmd = gfx_->beginFrame();
        if (!cmd)
            return nullptr;
        IDirect3DSurface9* target = renderTargets_[0];
        if (passOpen_ && passTarget_ == target && passDepth_ == depthStencil_)
            return cmd;
        closePass();

        gfx::PassDesc pass;
        pass.colourCount = 1;
        uint32_t width = 0, height = 0;
        GpuSurface g;
        if (internal(target))
        {
            pass.name = "back buffer";
            pass.colour[0].swapchain = true;
            gfx_->swapchainExtent(width, height);
            passColourFormat_ = gfx_->swapchainFormat();
        }
        else if (!gpuSurface(target, g) || (static_cast<const Surface*>(target)->usage() & D3DUSAGE_DEPTHSTENCIL))
        {
            static Counter counter("pass on a render target without a GPU texture (draws and clears skipped)",
                                   Kind::skip);
            counter.hit();
            return nullptr;
        }
        else if (g.mip != 0 || g.layer != 0)
        {
            static Counter counter("pass on a texture's lower mip level or cube face (draws and clears skipped)",
                                   Kind::skip);
            counter.hit();
            return nullptr;
        }
        else
        {
            static Counter counter("pass on a render target (Vulkan)", Kind::note);
            counter.hit();
            if (g.mirror)
                flush(*g.mirror);
            pass.name = "render target";
            pass.colour[0].texture = g.texture;
            width = g.width;
            height = g.height;
            gfx::Swizzle unused;
            gpuFormat(static_cast<const Surface*>(target)->image().format, passColourFormat_, unused);
        }
        passDepthFormat_ = gfx::Format::undefined;

        Surface* depth = static_cast<Surface*>(depthStencil_);
        if (depth && gpuSurfaces_.count(depth))
        {
            const Image& image = depth->image();
            if (image.width >= width && image.height >= height)
            {
                pass.depth.texture = depth->gpu();
                passDepthFormat_ = depthFormat(image.format);
            }
            else
            {
                static Counter counter("pass with a depth surface smaller than its target (depth dropped)",
                                       Kind::skip);
                counter.hit();
            }
        }
        if (clear)
        {
            if (clear->colour)
            {
                pass.colour[0].load = gfx::LoadOp::clear;
                pass.colour[0].clear = clear->colourValue;
            }
            if (clear->depth)
                pass.depth.depthLoad = gfx::LoadOp::clear;
            if (clear->stencil)
                pass.depth.stencilLoad = gfx::LoadOp::clear;
            pass.depth.clearDepth = clear->depthValue;
            pass.depth.clearStencil = clear->stencilValue;
        }
        cmd->beginPass(pass);  // a skipped pass (no swapchain image) still counts as open
        passOpen_ = true;
        passTarget_ = target;
        passDepth_ = depthStencil_;
        passColour_ = g.texture;
        return cmd;
    }

    // IDirect3DDevice9::Clear: the rectangles, or the whole viewport, intersected with the viewport
    // and with the scissor rectangle while the scissor test is on, as D3D9 does. A clear of the
    // whole target before anything else drew into the pass becomes the pass's load operation.
    HRESULT clear(DWORD n, const D3DRECT* rects, DWORD flags, D3DCOLOR colour, float z, DWORD stencil)
    {
        if ((n && !rects) || !(flags & (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)))
            return D3DERR_INVALIDCALL;
        ClearRequest request;
        request.colour = (flags & D3DCLEAR_TARGET) != 0;
        request.depth = (flags & D3DCLEAR_ZBUFFER) != 0;
        request.stencil = (flags & D3DCLEAR_STENCIL) != 0;
        request.colourValue = {((colour >> 16) & 0xFF) / 255.0f, ((colour >> 8) & 0xFF) / 255.0f,
                               (colour & 0xFF) / 255.0f, ((colour >> 24) & 0xFF) / 255.0f};
        request.depthValue = z;
        request.stencilValue = static_cast<uint8_t>(stencil);

        const RECT whole{0, 0, static_cast<LONG>(surfaceWidth(renderTargets_[0])),
                         static_cast<LONG>(surfaceHeight(renderTargets_[0]))};
        RECT limit{static_cast<LONG>(viewport_.X), static_cast<LONG>(viewport_.Y),
                   static_cast<LONG>(viewport_.X + viewport_.Width), static_cast<LONG>(viewport_.Y + viewport_.Height)};
        if (renderStates_[D3DRS_SCISSORTESTENABLE])
            limit = intersect(limit, scissor_);
        const bool wholeTarget = n == 0 && limit.left <= whole.left && limit.top <= whole.top &&
                                 limit.right >= whole.right && limit.bottom >= whole.bottom;

        const bool fresh = !(passOpen_ && passTarget_ == renderTargets_[0] && passDepth_ == depthStencil_);
        gfx::CommandList* cmd = openPass(wholeTarget && fresh ? &request : nullptr);
        if (!cmd)
            return D3D_OK;  // the target has no GPU texture yet; counted by openPass
        static Counter counter("IDirect3DDevice9::Clear (Vulkan)", Kind::note);
        counter.hit();
        if (wholeTarget && fresh)
            return D3D_OK;  // done by the load operations

        gfx::ClearValues values;
        values.colour = request.colour;
        values.colourValue = request.colourValue;
        values.depth = request.depth;
        values.depthValue = z;
        values.stencil = request.stencil;
        values.stencilValue = request.stencilValue;
        std::vector<gfx::Rect> clipped;
        const DWORD count = n ? n : 1;
        for (DWORD i = 0; i < count; ++i)
        {
            RECT r = limit;
            if (n)
                r = intersect(limit, RECT{rects[i].x1, rects[i].y1, rects[i].x2, rects[i].y2});
            if (r.right > r.left && r.bottom > r.top)
                clipped.push_back(gfx::Rect{r.left, r.top, static_cast<uint32_t>(r.right - r.left),
                                            static_cast<uint32_t>(r.bottom - r.top)});
        }
        if (!clipped.empty())
            cmd->clear(values, clipped.data(), static_cast<uint32_t>(clipped.size()));
        return D3D_OK;
    }

    static RECT intersect(const RECT& a, const RECT& b)
    {
        return RECT{std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right),
                    std::min(a.bottom, b.bottom)};
    }
    unsigned surfaceWidth(IDirect3DSurface9* s) const
    {
        return s ? static_cast<const Surface*>(s)->image().width : 0;
    }
    unsigned surfaceHeight(IDirect3DSurface9* s) const
    {
        return s ? static_cast<const Surface*>(s)->image().height : 0;
    }

    // Samplers 0-15, the displacement-map sampler and the four vertex samplers, as one index.
    static int samplerSlot(DWORD sampler)
    {
        if (sampler < 16)
            return static_cast<int>(sampler);
        if (sampler >= D3DDMAPSAMPLER && sampler <= D3DVERTEXTEXTURESAMPLER3)
            return 16 + static_cast<int>(sampler - D3DDMAPSAMPLER);
        return -1;
    }

    // Holds a reference on whatever is bound, as the D3D9 device does. The back buffer is part of
    // the device itself; binding it must not make the device hold a reference on itself.
    template <class T>
    void rebind(T*& slot, T* value)
    {
        if (value && !internal(value))
            value->AddRef();
        if (slot && !internal(slot))
            slot->Release();
        slot = value;
    }
    bool internal(const void* p) const
    {
        return backBuffer_ && p == static_cast<const void*>(static_cast<IDirect3DSurface9*>(backBuffer_));
    }

    template <class Slot, class Out>
    static HRESULT handOut(Slot* slot, Out** out, HRESULT whenEmpty)
    {
        *out = slot;
        if (!slot)
            return whenEmpty;
        slot->AddRef();
        return D3D_OK;
    }

    template <class T>
    static HRESULT setConstants(T* bank, UINT size, UINT first, const T* values, UINT count)
    {
        if (!values || first + count > size)
            return D3DERR_INVALIDCALL;
        std::memcpy(bank + first, values, count * sizeof(T));
        return D3D_OK;
    }
    template <class T>
    static HRESULT getConstants(const T* bank, UINT size, UINT first, T* values, UINT count)
    {
        if (!values || first + count > size)
            return D3DERR_INVALIDCALL;
        std::memcpy(values, bank + first, count * sizeof(T));
        return D3D_OK;
    }

    void applyPresentParameters(D3DPRESENT_PARAMETERS& params);

    // Census descriptions of a surface ("backbuffer", "rt 512x512 fmt21", "tex 256x256 fmt28"),
    // of a copy ("src -> dst") and of a draw's target (colour target 0, "+ds" with a depth
    // surface, "ff" without a vertex shader).
    std::string surfaceText(IDirect3DSurface9* surface) const
    {
        if (!surface)
            return "none";
        if (internal(surface))
            return "backbuffer";
        const Surface* s = static_cast<const Surface*>(surface);
        const Image& image = s->image();
        const char* kind = s->isTextureLevel()                    ? "tex"
                           : (s->usage() & D3DUSAGE_RENDERTARGET) ? "rt"
                           : (s->usage() & D3DUSAGE_DEPTHSTENCIL) ? "depth"
                                                                  : "surface";
        char text[96];
        const unsigned f = static_cast<unsigned>(image.format);
        if (f > 0xFFFF)
            std::snprintf(text, sizeof(text), "%s %ux%u %c%c%c%c", kind, image.width, image.height,
                          static_cast<char>(f), static_cast<char>(f >> 8), static_cast<char>(f >> 16),
                          static_cast<char>(f >> 24));
        else
            std::snprintf(text, sizeof(text), "%s %ux%u fmt%u", kind, image.width, image.height, f);
        return text;
    }
    std::string copyText(IDirect3DSurface9* src, IDirect3DSurface9* dst) const
    {
        return surfaceText(src) + " -> " + surfaceText(dst);
    }
    std::string drawTarget() const
    {
        std::string text = surfaceText(renderTargets_[0]);
        if (depthStencil_ && (renderStates_[D3DRS_ZENABLE] || renderStates_[D3DRS_STENCILENABLE]))
            text += " +ds";
        if (!vertexShader_)
            text += " ff";
        return text;
    }

    Direct3D* d3d_;
    std::unique_ptr<gfx::Device> gfx_;   // the Vulkan device and swapchain on the window
    std::set<Surface*> gpuSurfaces_;     // surfaces with a GPU texture, destroyed with the device
    std::set<Mirror*> mirrors_;          // textures with a GPU copy, destroyed with the device
    std::set<Mirror*> dirtyMirrors_;     // with images changed since their last upload
    gfx::Buffer readback_;               // readbacks of the back buffer and render targets
    uint64_t readbackSize_ = 0;
    bool passOpen_ = false;              // the frame has a pass open on these targets
    IDirect3DSurface9* passTarget_ = nullptr;
    IDirect3DSurface9* passDepth_ = nullptr;
    gfx::Texture passColour_;            // the open pass's colour texture; null for the swapchain
    gfx::Format passColourFormat_ = gfx::Format::undefined;  // the open pass's formats
    gfx::Format passDepthFormat_ = gfx::Format::undefined;

    // Statistics, logged when the device is destroyed: textures created by format, and uploads.
    struct FormatStats
    {
        unsigned long created = 0, gpu = 0, cpu = 0, unmapped = 0, failed = 0;
    };
    std::map<std::string, FormatStats> formatStats_;
    std::set<std::string> unmappedLogged_;
    unsigned long uploads_ = 0;
    uint64_t uploadBytes_ = 0;

    // BF2_REND_VK_TEXTURE_CHECK=1 (verifyUploads, countBinding).
    struct PendingCheck
    {
        Mirror* mirror;
        unsigned index;
    };
    bool checkUploads_ = false;
    std::deque<PendingCheck> pendingChecks_;
    gfx::Buffer checkBuffer_;
    uint64_t checkBufferSize_ = 0;
    unsigned long checked_ = 0, mismatched_ = 0, bindsGpu_ = 0, bindsCpu_ = 0;
    std::set<std::string> cpuBound_;
    D3DDEVICE_CREATION_PARAMETERS creation_;
    D3DPRESENT_PARAMETERS params_;
    Image backBufferImage_;
    Surface* backBuffer_ = nullptr;      // sub-object of the device
    SwapChain* swapChain_ = nullptr;     // sub-object of the device
    IDirect3DSurface9* renderTargets_[4] = {};
    IDirect3DSurface9* depthStencil_ = nullptr;
    IDirect3DBaseTexture9* textures_[21] = {};
    Stream streams_[16];
    IDirect3DIndexBuffer9* indices_ = nullptr;
    IDirect3DVertexDeclaration9* vertexDeclaration_ = nullptr;
    IDirect3DVertexShader9* vertexShader_ = nullptr;
    IDirect3DPixelShader9* pixelShader_ = nullptr;
    DWORD fvf_ = 0;
    DWORD renderStates_[256] = {};
    DWORD samplerStates_[21][14] = {};
    DWORD stageStates_[8][33] = {};
    std::map<int, D3DMATRIX> transforms_;
    D3DVIEWPORT9 viewport_ = {};
    D3DMATERIAL9 material_ = {};
    std::map<DWORD, D3DLIGHT9> lights_;
    std::map<DWORD, BOOL> lightEnabled_;
    float clipPlanes_[6][4] = {};
    RECT scissor_ = {};
    BOOL softwareVertexProcessing_ = FALSE;
    float nPatchMode_ = 0.0f;
    D3DGAMMARAMP gamma_ = {};
    float vsFloat_[256 * 4] = {};
    int vsInt_[16 * 4] = {};
    BOOL vsBool_[16] = {};
    float psFloat_[224 * 4] = {};
    int psInt_[16 * 4] = {};
    BOOL psBool_[16] = {};
};

HRESULT getDevice(Device* device, IDirect3DDevice9** out)
{
    if (!out)
        return D3DERR_INVALIDCALL;
    *out = device;
    if (!device)
        return D3DERR_INVALIDCALL;
    device->AddRef();
    return D3D_OK;
}

HRESULT Surface::GetContainer(REFIID iid, void** out)
{
    if (!out)
        return D3DERR_INVALIDCALL;
    if (container_)
        return container_->QueryInterface(iid, out);
    if (info_.device)
        return info_.device->QueryInterface(iid, out);
    *out = nullptr;
    return E_NOINTERFACE;
}

class SwapChain final : public Object<SwapChain, IDirect3DSwapChain9>
{
public:
    explicit SwapChain(Device* device) : device_(device) { setContainer(device); }
    ~SwapChain() {}

    static bool hasIid(REFIID iid) { return matchIid(iid, {&IID_IUnknown, &IID_IDirect3DSwapChain9}); }

    HRESULT STDMETHODCALLTYPE Present(const RECT* a, const RECT* b, HWND w, const RGNDATA* r, DWORD) override
    {
        return device_->Present(a, b, w, r);
    }
    HRESULT STDMETHODCALLTYPE GetFrontBufferData(IDirect3DSurface9*) override
    {
        static Counter counter("IDirect3DSwapChain9::GetFrontBufferData", Kind::refuse);
        counter.hit();
        return D3DERR_INVALIDCALL;
    }
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface9** out) override
    {
        return device_->GetBackBuffer(0, index, type, out);
    }
    HRESULT STDMETHODCALLTYPE GetRasterStatus(D3DRASTER_STATUS* status) override
    {
        return device_->GetRasterStatus(0, status);
    }
    HRESULT STDMETHODCALLTYPE GetDisplayMode(D3DDISPLAYMODE* mode) override
    {
        return device_->GetDisplayMode(0, mode);
    }
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** out) override { return getDevice(device_, out); }
    HRESULT STDMETHODCALLTYPE GetPresentParameters(D3DPRESENT_PARAMETERS* out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        *out = device_->presentParameters();
        return D3D_OK;
    }

private:
    Device* device_;
};

// What Direct3D 9 does to the calling thread's x87 control word when a device is created without
// D3DCREATE_FPU_PRESERVE, as DXVK reproduces it: single precision, round to nearest, all
// exceptions masked. The client relies on it: its arithmetic is rounded to 24 bits from then on
// (Platform/X87Compat.h), and results such as the Swiff viewport's height depend on it.
void setupFpu()
{
#if defined(__i386__) || defined(__x86_64__)
    uint16_t control = 0;
    __asm__ __volatile__("fnstcw %0" : "=m"(control));
    control = static_cast<uint16_t>((control & 0xF0C0u) | 0x003Fu);
    __asm__ __volatile__("fldcw %0" : : "m"(control));
    static Counter counter("CreateDevice set the x87 control word to single precision (no FPU_PRESERVE)",
                           Kind::note);
    counter.hit();
#endif
}

class Direct3D final : public Gen_IDirect3D9<Direct3D>
{
public:
    Direct3D() {}
    ~Direct3D() {}

    UINT STDMETHODCALLTYPE GetAdapterCount() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetAdapterIdentifier(UINT adapter, DWORD, D3DADAPTER_IDENTIFIER9* id) override
    {
        if (adapter != 0 || !id)
            return D3DERR_INVALIDCALL;
        std::memset(id, 0, sizeof(*id));
        std::snprintf(id->Driver, sizeof(id->Driver), "rend-vk");
        std::snprintf(id->Description, sizeof(id->Description), "rend-vk D3D9 off (no GPU work)");
        std::snprintf(id->DeviceName, sizeof(id->DeviceName), "\\\\.\\DISPLAY1");
        id->WHQLLevel = 1;
        return D3D_OK;
    }
    UINT STDMETHODCALLTYPE GetAdapterModeCount(UINT adapter, D3DFORMAT format) override
    {
        if (adapter != 0 || !isDisplayFormat(format))
            return 0;
        return static_cast<UINT>(displayModes().size());
    }
    HRESULT STDMETHODCALLTYPE EnumAdapterModes(UINT adapter, D3DFORMAT format, UINT index,
                                               D3DDISPLAYMODE* mode) override
    {
        if (adapter != 0 || !mode || !isDisplayFormat(format))
            return D3DERR_INVALIDCALL;
        const std::vector<D3DDISPLAYMODE> modes = displayModes();
        if (index >= modes.size())
            return D3DERR_INVALIDCALL;
        *mode = modes[index];
        mode->Format = format;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAdapterDisplayMode(UINT adapter, D3DDISPLAYMODE* mode) override
    {
        if (adapter != 0 || !mode)
            return D3DERR_INVALIDCALL;
        desktopMode(mode);
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE CheckDeviceType(UINT adapter, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, BOOL) override
    {
        return adapter == 0 ? D3D_OK : D3DERR_INVALIDCALL;
    }
    HRESULT STDMETHODCALLTYPE CheckDeviceFormat(UINT adapter, D3DDEVTYPE, D3DFORMAT, DWORD, D3DRESOURCETYPE,
                                                D3DFORMAT) override
    {
        return adapter == 0 ? D3D_OK : D3DERR_INVALIDCALL;
    }
    HRESULT STDMETHODCALLTYPE CheckDeviceMultiSampleType(UINT adapter, D3DDEVTYPE, D3DFORMAT, BOOL,
                                                         D3DMULTISAMPLE_TYPE type, DWORD* quality) override
    {
        if (adapter != 0 || static_cast<int>(type) > 8)
            return D3DERR_NOTAVAILABLE;
        if (quality)
            *quality = 1;
        return D3D_OK;
    }
    HRESULT STDMETHODCALLTYPE CheckDepthStencilMatch(UINT adapter, D3DDEVTYPE, D3DFORMAT, D3DFORMAT,
                                                     D3DFORMAT) override
    {
        return adapter == 0 ? D3D_OK : D3DERR_INVALIDCALL;
    }
    HRESULT STDMETHODCALLTYPE CheckDeviceFormatConversion(UINT adapter, D3DDEVTYPE, D3DFORMAT, D3DFORMAT) override
    {
        return adapter == 0 ? D3D_OK : D3DERR_INVALIDCALL;
    }
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(UINT adapter, D3DDEVTYPE, D3DCAPS9* caps) override
    {
        if (adapter != 0 || !caps)
            return D3DERR_INVALIDCALL;
        fillCaps(caps);
        return D3D_OK;
    }
    HMONITOR STDMETHODCALLTYPE GetAdapterMonitor(UINT) override { return nullptr; }
    HRESULT STDMETHODCALLTYPE CreateDevice(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                                           D3DPRESENT_PARAMETERS* params, IDirect3DDevice9** out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        *out = nullptr;
        if (adapter != 0 || !params)
            return D3DERR_INVALIDCALL;
        D3DDEVICE_CREATION_PARAMETERS creation;
        creation.AdapterOrdinal = adapter;
        creation.DeviceType = type;
        creation.hFocusWindow = focus;
        creation.BehaviorFlags = flags;
        std::fprintf(stderr, "[rend-vk] D3D9 off: CreateDevice %ux%u, window %p\n",
                     params->BackBufferWidth, params->BackBufferHeight,
                     static_cast<void*>(params->hDeviceWindow ? params->hDeviceWindow : focus));
        std::fflush(stderr);
        gfx::DeviceDesc desc;
        desc.window = params->hDeviceWindow ? params->hDeviceWindow : focus;
        desc.presentMode = presentMode(*params);
        std::unique_ptr<gfx::Device> gfx = gfx::Device::create(desc);
        if (!gfx)
        {
            std::fprintf(stderr, "[rend-vk] D3D9 off: CreateDevice failed: no Vulkan device\n");
            std::fflush(stderr);
            return D3DERR_NOTAVAILABLE;
        }
        *out = new Device(this, creation, *params, std::move(gfx));
        if (!(flags & D3DCREATE_FPU_PRESERVE))
            setupFpu();
        if (rendvk_prepare_pipelines)
            rendvk_prepare_pipelines();
        return D3D_OK;
    }
};

Device::Device(Direct3D* d3d, const D3DDEVICE_CREATION_PARAMETERS& creation,
               const D3DPRESENT_PARAMETERS& params, std::unique_ptr<gfx::Device> gfx)
    : d3d_(d3d), gfx_(std::move(gfx)), creation_(creation), params_(params)
{
    d3d_->AddRef();
    for (Stream& s : streams_)
        s.frequency = 1;
    swapChain_ = new SwapChain(this);
    const char* check = std::getenv("BF2_REND_VK_TEXTURE_CHECK");
    checkUploads_ = check && std::strcmp(check, "0") != 0;
    D3DPRESENT_PARAMETERS copy = params;
    applyPresentParameters(copy);
    defaultRenderStates(renderStates_, params_.EnableAutoDepthStencil != FALSE);
    g_device = this;
}

Device::~Device()
{
    if (g_device == this)
        g_device = nullptr;
    closePass();
    for (IDirect3DSurface9*& rt : renderTargets_)
        rebind(rt, static_cast<IDirect3DSurface9*>(nullptr));
    rebind(depthStencil_, static_cast<IDirect3DSurface9*>(nullptr));
    for (IDirect3DBaseTexture9*& t : textures_)
        rebind(t, static_cast<IDirect3DBaseTexture9*>(nullptr));
    for (Stream& s : streams_)
        rebind(s.buffer, static_cast<IDirect3DVertexBuffer9*>(nullptr));
    rebind(indices_, static_cast<IDirect3DIndexBuffer9*>(nullptr));
    rebind(vertexDeclaration_, static_cast<IDirect3DVertexDeclaration9*>(nullptr));
    rebind(vertexShader_, static_cast<IDirect3DVertexShader9*>(nullptr));
    rebind(pixelShader_, static_cast<IDirect3DPixelShader9*>(nullptr));
    delete backBuffer_;
    delete swapChain_;
    gfx_->destroy(readback_);
    gfx_->destroy(checkBuffer_);
    // Surfaces and textures the renderer still holds lose their GPU textures now, while the device
    // exists.
    for (Surface* surface : gpuSurfaces_)
    {
        gfx_->destroy(surface->gpu());
        surface->setGpu(gfx::Texture());
    }
    gpuSurfaces_.clear();
    for (Mirror* m : mirrors_)
    {
        gfx_->destroy(m->gpu);
        m->gpu = gfx::Texture();
    }
    mirrors_.clear();
    dirtyMirrors_.clear();

    std::string formats;
    for (const auto& f : formatStats_)
    {
        char entry[128];
        std::snprintf(entry, sizeof(entry), "%s%s %lu (%lu GPU, %lu CPU pool%s)", formats.empty() ? "" : ", ",
                      f.first.c_str(), f.second.created, f.second.gpu, f.second.cpu,
                      f.second.unmapped ? ", some without a GPU format" : f.second.failed ? ", some failed" : "");
        formats += entry;
    }
    std::fprintf(stderr, "[rend-vk] D3D9 off: textures created by format: %s\n", formats.empty() ? "none" : formats.c_str());
    std::fprintf(stderr, "[rend-vk] D3D9 off: %lu texture images uploaded, %.1f MB\n", uploads_,
                 double(uploadBytes_) / (1024.0 * 1024.0));
    if (checkUploads_)
    {
        std::string cpu;
        for (const std::string& f : cpuBound_)
            cpu += (cpu.empty() ? "" : ", ") + f;
        std::fprintf(stderr,
                     "[rend-vk] D3D9 off: upload readback: %lu uploads read back, %lu differed; %lu bindings of "
                     "textures with a GPU copy, %lu without%s%s\n",
                     checked_, mismatched_, bindsGpu_, bindsCpu_, cpu.empty() ? "" : ": ", cpu.c_str());
    }
    std::fflush(stderr);
    d3d_->Release();
}

void Mirror::markDirty(unsigned i)
{
    if (!gpu || i >= dirty.size())
        return;
    dirty[i] = 1;
    anyDirty = true;
    device->mirrorDirty(this);
}

void releaseMirror(Mirror& mirror)
{
    if (mirror.device && mirror.gpu)
        mirror.device->releaseMirror(&mirror);
}

void beforeLock(Device* device, Surface* surface)
{
    if (device)
        device->lockingSurface(surface);
}

void releaseGpu(Device* device, Surface* surface)
{
    if (device && surface->gpu())
        device->releaseSurface(surface);
}

// Takes the window size for a zero back-buffer extent, as D3D9 does, and rebuilds the back buffer
// and the automatic depth buffer. The back buffer is a sub-object of the device; the depth buffer
// is an ordinary surface held through the depth binding.
void Device::applyPresentParameters(D3DPRESENT_PARAMETERS& params)
{
    HWND window = params.hDeviceWindow ? params.hDeviceWindow : creation_.hFocusWindow;
    if ((!params.BackBufferWidth || !params.BackBufferHeight) && window)
    {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(reinterpret_cast<SDL_Window*>(window), &w, &h);
        if (!params.BackBufferWidth)
            params.BackBufferWidth = static_cast<UINT>(std::max(w, 1));
        if (!params.BackBufferHeight)
            params.BackBufferHeight = static_cast<UINT>(std::max(h, 1));
    }
    if (params.BackBufferFormat == D3DFMT_UNKNOWN)
        params.BackBufferFormat = D3DFMT_X8R8G8B8;
    if (params.BackBufferCount == 0)
        params.BackBufferCount = 1;
    params_ = params;

    rebind(renderTargets_[0], static_cast<IDirect3DSurface9*>(nullptr));
    delete backBuffer_;
    backBufferImage_ = Image();
    backBufferImage_.format = params.BackBufferFormat;
    backBufferImage_.width = params.BackBufferWidth;
    backBufferImage_.height = params.BackBufferHeight;
    backBuffer_ = new Surface(info(D3DUSAGE_RENDERTARGET, D3DPOOL_DEFAULT), &backBufferImage_,
                              params.MultiSampleType, static_cast<IDirect3DDevice9*>(this));
    rebind(renderTargets_[0], static_cast<IDirect3DSurface9*>(backBuffer_));

    rebind(depthStencil_, static_cast<IDirect3DSurface9*>(nullptr));
    if (params.EnableAutoDepthStencil)
    {
        IDirect3DSurface9* depth = nullptr;
        createSurface(params.BackBufferWidth, params.BackBufferHeight, params.AutoDepthStencilFormat,
                      params.MultiSampleType, D3DUSAGE_DEPTHSTENCIL, D3DPOOL_DEFAULT, &depth);
        rebind(depthStencil_, depth);
        depth->Release();
    }

    viewport_.X = viewport_.Y = 0;
    viewport_.Width = params.BackBufferWidth;
    viewport_.Height = params.BackBufferHeight;
    viewport_.MinZ = 0.0f;
    viewport_.MaxZ = 1.0f;
    scissor_.left = scissor_.top = 0;
    scissor_.right = static_cast<LONG>(params.BackBufferWidth);
    scissor_.bottom = static_cast<LONG>(params.BackBufferHeight);
}

HRESULT Device::GetDirect3D(IDirect3D9** out)
{
    if (!out)
        return D3DERR_INVALIDCALL;
    *out = d3d_;
    d3d_->AddRef();
    return D3D_OK;
}

HRESULT Device::GetSwapChain(UINT index, IDirect3DSwapChain9** out)
{
    if (!out)
        return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (index != 0)
        return D3DERR_INVALIDCALL;
    *out = swapChain_;
    swapChain_->AddRef();
    return D3D_OK;
}

IDirect3D9* WINAPI create(UINT)
{
    std::fprintf(stderr, "[rend-vk] D3D9 off: Direct3DCreate9 bound to the stand-in; DXVK is not loaded\n");
    std::fflush(stderr);
    return new Direct3D();
}

} // namespace
} // namespace d3d9off

namespace bridge {

gfx::Device* device()
{
    return d3d9off::g_device ? d3d9off::g_device->graphics() : nullptr;
}

gfx::CommandList* pass(DrawState* state)
{
    if (!d3d9off::g_device)
    {
        static d3d9off::Counter counter("rendvk::bridge::pass without a D3D9 device", d3d9off::Kind::refuse);
        counter.hit();
        return nullptr;
    }
    return d3d9off::g_device->bridgePass(state);
}

void endPass()
{
    if (d3d9off::g_device)
        d3d9off::g_device->bridgeEndPass();
}

bool backBufferFormats(gfx::Format& colour, gfx::Format& depth)
{
    if (!d3d9off::g_device)
        return false;
    d3d9off::g_device->backBufferFormats(colour, depth);
    return true;
}

gfx::Texture texture(const void* d3dTexture)
{
    if (!d3d9off::g_device || !d3dTexture)
        return gfx::Texture();
    // The renderer holds the forwarding layer's wrapper; its SetTexture unwraps the same way.
    IDirect3DBaseTexture9* real = bf2fwd::Real_IDirect3DBaseTexture9(
        static_cast<sub::IDirect3DBaseTexture9*>(const_cast<void*>(d3dTexture)));
    return d3d9off::g_device->bridgeTexture(real);
}

} // namespace bridge
} // namespace rendvk

// Replaces D3D9Forward/Native/Loader.cpp in the Vulkan build: the forwarding layer asks here for
// the functions it would otherwise bind from libdxvk_d3d9.so.0.
extern "C" void* bf2fwd_GetProc(const char* module, const char* name)
{
    if (std::strcmp(module, "d3d9.dll") == 0 && std::strcmp(name, "Direct3DCreate9") == 0)
        return reinterpret_cast<void*>(&rendvk::d3d9off::create);
    std::fprintf(stderr, "[FRONTIER] bf2fwd_GetProc (rend-vk D3D9 off): no stand-in for %s!%s\n", module, name);
    std::fflush(stderr);
    std::abort();
}
