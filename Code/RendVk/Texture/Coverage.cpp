// rend-rewrite M5.4: coverage-preserving mips (Coverage.h). Shaders/coverage.slang.
#include "Coverage.h"

#include "Texture.h"

#include "../D3D9Off/Bridge.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace rendvk {
namespace coverage {

namespace {

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("[rend-vk] coverage: ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
    va_end(args);
}

// Shaders/coverage.slang, the kinds and Push.
constexpr uint32_t kBc3 = 0;
constexpr uint32_t kBc2 = 1;
constexpr uint32_t kRgba8 = 2;

struct Push
{
    uint32_t buffer, offset, width, height, kind, histogram, scales, mip, mips;
    float cutoff;
    uint32_t pad[2];
};
static_assert(sizeof(Push) == 48, "Push matches coverage.slang");

struct Entry
{
    gfx::Texture texture;
    float cutoff = 0.0f;
    std::string name;
    bool loggedCutoff = false;
};

struct State
{
    gfx::Pipeline histogram, resolve, rewrite;
    std::map<std::pair<uint32_t, uint32_t>, Entry> entries;  // by handle
    std::vector<std::pair<uint32_t, uint32_t>> queue;
    uint32_t rewritten = 0;
};

State& state()
{
    static State s;
    return s;
}

std::pair<uint32_t, uint32_t> key(gfx::Texture t)
{
    return {t.index, t.generation};
}

// The pass's kind for a format, or -1: not rewritten (`why` says why).
int kindOf(gfx::Format f, const char*& why)
{
    using gfx::Format;
    switch (f)
    {
    case Format::bc3Unorm: case Format::bc3Srgb: return int(kBc3);
    case Format::bc2Unorm: case Format::bc2Srgb: return int(kBc2);
    case Format::rgba8Unorm: case Format::rgba8Srgb: case Format::bgra8Unorm: case Format::bgra8Srgb: return int(kRgba8);
    case Format::bc1Unorm: case Format::bc1Srgb: why = "BC1's alpha is one bit"; return -1;
    default: why = "its format has no alpha this step rewrites"; return -1;
    }
}

uint32_t units(uint32_t kind, uint32_t w, uint32_t h)
{
    return kind == kRgba8 ? w * h : ((w + 3) / 4) * ((h + 3) / 4);
}

uint64_t align16(uint64_t v)
{
    return (v + 15) & ~uint64_t(15);
}

bool makePipelines(gfx::Device& device)
{
    State& s = state();
    if (s.histogram && s.resolve && s.rewrite)
        return true;
    gfx::ComputePipelineDesc cd;
    cd.module = "coverage";
    cd.entry = "histogramCs";
    cd.name = "coverage histogram";
    s.histogram = device.createComputePipeline(cd);
    cd.entry = "resolveCs";
    cd.name = "coverage resolve";
    s.resolve = device.createComputePipeline(cd);
    cd.entry = "rewriteCs";
    cd.name = "coverage rewrite";
    s.rewrite = device.createComputePipeline(cd);
    return s.histogram && s.resolve && s.rewrite;
}

// Records the rewrite of `texture`'s mips at `cutoff`. Returns false, after logging why with
// `name`, when it cannot be done; nothing is recorded then.
bool record(gfx::Device& device, gfx::CommandList& cmd, gfx::Texture texture, float cutoff, const char* name)
{
    State& s = state();
    gfx::TextureDesc desc;
    if (!device.describe(texture, desc))
        return false;  // gone before its turn: its material queues the new image
    if (desc.mipLevels < 2)
        return false;  // nothing below the top level
    const char* why = nullptr;
    const int kind = kindOf(desc.format, why);
    if (desc.type != gfx::TextureType::tex2D || desc.layers != 1 || kind < 0)
    {
        logf("%s: left as it is (%s)", name, why ? why : "not a plain 2D texture");
        return false;
    }
    if (!makePipelines(device))
        return false;  // logged by the graphics layer

    // The mips, the histograms, the scales.
    std::vector<uint64_t> offsets(desc.mipLevels);
    uint64_t size = 0;
    for (uint32_t m = 0; m < desc.mipLevels; ++m)
    {
        offsets[m] = size;
        size += align16(texture::mipBytes(desc.format, std::max(desc.width >> m, 1u), std::max(desc.height >> m, 1u), 1));
    }
    const uint64_t histogram = size;
    size += uint64_t(desc.mipLevels) * 1024;
    const uint64_t scales = size;
    size += align16(uint64_t(desc.mipLevels) * 4);
    gfx::BufferDesc bd;
    bd.size = size;
    bd.usage = gfx::BufferUsage::storage;
    bd.name = "coverage mips";
    const gfx::Buffer buffer = device.createBuffer(bd);
    if (!buffer)
    {
        logf("%s: no buffer for its mips; left as it is", name);
        return false;
    }

    for (uint32_t m = 0; m < desc.mipLevels; ++m)
        cmd.copyToBuffer(texture, m, 0, buffer, offsets[m]);
    cmd.fill(buffer, histogram, size - histogram, 0);
    Push push{device.descriptor(buffer), 0, 0, 0, uint32_t(kind), uint32_t(histogram), uint32_t(scales), 0,
              desc.mipLevels, cutoff, {0, 0}};
    for (uint32_t m = 0; m < desc.mipLevels; ++m)
    {
        push.mip = m;
        push.offset = uint32_t(offsets[m]);
        push.width = std::max(desc.width >> m, 1u);
        push.height = std::max(desc.height >> m, 1u);
        cmd.dispatch(s.histogram, &push, sizeof(push), (units(push.kind, push.width, push.height) + 63) / 64, 1, 1,
                     "coverage");
    }
    cmd.dispatch(s.resolve, &push, sizeof(push), 1, 1, 1, "coverage");
    for (uint32_t m = 1; m < desc.mipLevels; ++m)
    {
        push.mip = m;
        push.offset = uint32_t(offsets[m]);
        push.width = std::max(desc.width >> m, 1u);
        push.height = std::max(desc.height >> m, 1u);
        cmd.dispatch(s.rewrite, &push, sizeof(push), (units(push.kind, push.width, push.height) + 63) / 64, 1, 1,
                     "coverage");
        cmd.copyToTexture(buffer, offsets[m], texture, m, 0);
    }
    device.destroy(buffer);  // once the GPU is done with this frame
    ++s.rewritten;
    return true;
}

// The start-up check (Coverage.h): a 128x128 texture whose top level is soft-edged blobs (a value
// noise on a 12-texel lattice, alpha rising from 0 to 1 over a band of it), box-filtered down to
// 1x1, so its mips' blobs blur and shrink at a cutoff of 0.5, as leaves on a card do. Stored as BC3
// (colour a fixed block) and as RGBA8; both rewritten, read back and decoded.
namespace check {

constexpr uint32_t kSize = 128;
constexpr uint32_t kMips = 8;
constexpr float kCutoff = 0.5f;

float lattice(int32_t x, int32_t y)
{
    uint32_t h = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u;
    h = (h ^ (h >> 13)) * 0x5bd1e995u;
    h ^= h >> 15;
    return float(h & 0xFFFF) / 65535.0f;
}

uint8_t topAlpha(uint32_t x, uint32_t y)
{
    const float fx = float(x) / 12.0f, fy = float(y) / 12.0f;
    const int32_t ix = int32_t(fx), iy = int32_t(fy);
    float u = fx - float(ix), v = fy - float(iy);
    u = u * u * (3.0f - 2.0f * u);
    v = v * v * (3.0f - 2.0f * v);
    const float n = (lattice(ix, iy) * (1.0f - u) + lattice(ix + 1, iy) * u) * (1.0f - v) +
                    (lattice(ix, iy + 1) * (1.0f - u) + lattice(ix + 1, iy + 1) * u) * v;
    const float a = std::min(1.0f, std::max(0.0f, (n - 0.55f) * 8.0f));
    return uint8_t(a * 255.0f + 0.5f);
}

// The alpha of every mip, box-filtered from the top level.
std::vector<std::vector<uint8_t>> alphaMips()
{
    std::vector<std::vector<uint8_t>> mips(kMips);
    mips[0].resize(kSize * kSize);
    for (uint32_t y = 0; y < kSize; ++y)
        for (uint32_t x = 0; x < kSize; ++x)
            mips[0][y * kSize + x] = topAlpha(x, y);
    for (uint32_t m = 1; m < kMips; ++m)
    {
        const uint32_t w = kSize >> m, pw = kSize >> (m - 1);
        mips[m].resize(w * w);
        for (uint32_t y = 0; y < w; ++y)
            for (uint32_t x = 0; x < w; ++x)
            {
                const auto& p = mips[m - 1];
                const uint32_t sum = p[2 * y * pw + 2 * x] + p[2 * y * pw + 2 * x + 1] + p[(2 * y + 1) * pw + 2 * x] +
                                     p[(2 * y + 1) * pw + 2 * x + 1];
                mips[m][y * w + x] = uint8_t((sum + 2) / 4);
            }
    }
    return mips;
}

// BC3 blocks of one mip: the alpha block (as coverage.slang encodes it) and a fixed colour block.
const uint8_t kColourBlock[8] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0};

std::vector<uint8_t> encodeBc3(const std::vector<uint8_t>& alpha, uint32_t w)
{
    const uint32_t bw = (w + 3) / 4;
    std::vector<uint8_t> out(bw * bw * 16);
    for (uint32_t by = 0; by < bw; ++by)
        for (uint32_t bx = 0; bx < bw; ++bx)
        {
            uint8_t a[16];
            for (uint32_t t = 0; t < 16; ++t)
            {
                const uint32_t x = std::min(bx * 4 + (t & 3), w - 1), y = std::min(by * 4 + (t >> 2), w - 1);
                a[t] = alpha[y * w + x];
            }
            const uint8_t hi = *std::max_element(a, a + 16), lo = *std::min_element(a, a + 16);
            uint64_t bits = 0;
            if (hi > lo)
                for (uint32_t t = 0; t < 16; ++t)
                {
                    const uint32_t k = uint32_t(std::min(7.0f, std::max(0.0f, (hi - a[t]) / float(hi - lo) * 7.0f + 0.5f)));
                    const uint64_t index = k == 0 ? 0 : k == 7 ? 1 : k + 1;
                    bits |= index << (3 * t);
                }
            uint8_t* b = &out[(by * bw + bx) * 16];
            b[0] = hi;
            b[1] = lo;
            for (int i = 0; i < 6; ++i)
                b[2 + i] = uint8_t(bits >> (8 * i));
            std::memcpy(b + 8, kColourBlock, 8);
        }
    return out;
}

// Texel (x, y)'s alpha of BC3 data, `w` texels wide.
float decodeBc3(const uint8_t* blocks, uint32_t w, uint32_t x, uint32_t y)
{
    const uint8_t* b = blocks + ((y / 4) * ((w + 3) / 4) + x / 4) * 16;
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i)
        bits |= uint64_t(b[2 + i]) << (8 * i);
    const uint32_t index = uint32_t(bits >> (3 * ((y % 4) * 4 + x % 4))) & 7;
    const float a0 = b[0], a1 = b[1];
    if (index == 0)
        return a0;
    if (index == 1)
        return a1;
    if (a0 > a1)
        return ((8 - index) * a0 + (index - 1) * a1) / 7.0f;
    if (index >= 6)
        return index == 6 ? 0.0f : 255.0f;
    return ((6 - index) * a0 + (index - 1) * a1) / 5.0f;
}

float coverageOf(const std::vector<float>& alpha)
{
    uint32_t n = 0;
    for (float a : alpha)
        n += a + 0.5f >= kCutoff * 255.0f ? 1 : 0;
    return alpha.empty() ? 0.0f : float(n) / float(alpha.size());
}

} // namespace check

void runCheck(gfx::Device& device)
{
    using namespace check;
    const std::vector<std::vector<uint8_t>> alpha = alphaMips();

    gfx::TextureDesc td;
    td.width = td.height = kSize;
    td.mipLevels = kMips;
    td.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::copySource;
    td.format = gfx::Format::bc3Unorm;
    td.name = "coverage check: BC3";
    const gfx::Texture bc3 = device.createTexture(td);
    td.format = gfx::Format::rgba8Unorm;
    td.name = "coverage check: RGBA8";
    const gfx::Texture rgba = device.createTexture(td);
    uint64_t bytes = 0;
    std::vector<uint64_t> bc3At(kMips), rgbaAt(kMips);
    for (uint32_t m = 0; m < kMips; ++m)
    {
        const uint32_t w = kSize >> m;
        bc3At[m] = bytes;
        bytes += align16(((w + 3) / 4) * ((w + 3) / 4) * 16);
        rgbaAt[m] = bytes;
        bytes += align16(w * w * 4);
        if (bc3)
            device.upload(bc3, m, 0, encodeBc3(alpha[m], w).data());
        std::vector<uint8_t> texels(w * w * 4);
        for (uint32_t i = 0; i < w * w; ++i)
        {
            texels[i * 4 + 0] = uint8_t(i * 7);
            texels[i * 4 + 1] = uint8_t(i * 13);
            texels[i * 4 + 2] = uint8_t(m * 40);
            texels[i * 4 + 3] = alpha[m][i];
        }
        if (rgba)
            device.upload(rgba, m, 0, texels.data());
    }
    gfx::BufferDesc bd;
    bd.size = bytes;
    bd.memory = gfx::Memory::readback;
    bd.name = "coverage check: readback";
    const gfx::Buffer readback = device.createBuffer(bd);

    bool ok = bc3 && rgba && readback;
    gfx::CommandList* const cmd = ok ? device.beginFrame() : nullptr;
    if (cmd)
    {
        ok = record(device, *cmd, bc3, kCutoff, "coverage check: BC3") &&
             record(device, *cmd, rgba, kCutoff, "coverage check: RGBA8");
        for (uint32_t m = 0; m < kMips && ok; ++m)
            ok = cmd->copyToBuffer(bc3, m, 0, readback, bc3At[m]) && cmd->copyToBuffer(rgba, m, 0, readback, rgbaAt[m]);
        ok = device.finish() && ok;
    }
    else
        ok = false;

    unsigned mismatches = 0;
    float worstBefore = 0.0f;
    if (ok)
    {
        const uint8_t* data = static_cast<const uint8_t*>(device.mapped(readback));
        std::vector<float> top;
        for (uint8_t a : alpha[0])
            top.push_back(a);
        const float want = coverageOf(top);
        for (uint32_t m = 0; m < kMips; ++m)
        {
            const uint32_t w = kSize >> m;
            std::vector<float> before, fromBc3, fromRgba;
            bool colourKept = true;
            for (uint32_t y = 0; y < w; ++y)
                for (uint32_t x = 0; x < w; ++x)
                {
                    before.push_back(alpha[m][y * w + x]);
                    fromBc3.push_back(decodeBc3(data + bc3At[m], w, x, y));
                    const uint8_t* t = data + rgbaAt[m] + (y * w + x) * 4;
                    fromRgba.push_back(t[3]);
                    const uint32_t i = y * w + x;
                    colourKept = colourKept && t[0] == uint8_t(i * 7) && t[1] == uint8_t(i * 13) && t[2] == uint8_t(m * 40);
                }
            for (uint32_t b = 0; b < ((w + 3) / 4) * ((w + 3) / 4); ++b)
                colourKept = colourKept && std::memcmp(data + bc3At[m] + b * 16 + 8, kColourBlock, 8) == 0;
            // Mips of fewer than 256 texels cannot hold a share much finer than their texels
            // allow; only their colour is checked.
            const float tolerance = 0.03f;
            const float gotBc3 = coverageOf(fromBc3), gotRgba = coverageOf(fromRgba);
            worstBefore = std::max(worstBefore, std::fabs(coverageOf(before) - want));
            const bool covered = w * w < 256 || (std::fabs(gotBc3 - want) <= tolerance && std::fabs(gotRgba - want) <= tolerance);
            if (!covered || !colourKept)
            {
                ++mismatches;
                logf("check: mip %u covers %.3f (BC3) and %.3f (RGBA8) at %.2f, %.3f before; the top level %.3f%s", m,
                     gotBc3, gotRgba, kCutoff, coverageOf(before), want, colourKept ? "" : "; colour changed");
            }
        }
        if (worstBefore < 0.1f)
        {
            ++mismatches;
            logf("check: the test texture's mips lose only %.3f of coverage; the check proves nothing", worstBefore);
        }
    }

    device.destroy(bc3);
    device.destroy(rgba);
    device.destroy(readback);
    if (ok && mismatches == 0)
    {
        logf("check: BC3 and RGBA8 mips keep the top level's coverage at %.2f (up to %.2f lost without the step), "
             "colour kept",
             kCutoff, worstBefore);
        return;
    }
    logf("check FAILED (%s); stopping", ok ? "results differ" : "the check could not run");
    std::abort();
}

} // namespace

void preserve(gfx::Texture texture, float cutoff, const char* name)
{
    if (!texture || !(cutoff > 0.0f && cutoff < 1.0f))
        return;
    State& s = state();
    const auto k = key(texture);
    auto found = s.entries.find(k);
    if (found != s.entries.end())
    {
        Entry& e = found->second;
        if (std::fabs(e.cutoff - cutoff) > 1e-3f && !e.loggedCutoff)
        {
            e.loggedCutoff = true;
            logf("%s: cut out at %.3f too; its mips keep the coverage at %.3f, the first cutoff", name ? name : "(unnamed)",
                 cutoff, e.cutoff);
        }
        return;
    }
    Entry e;
    e.texture = texture;
    e.cutoff = cutoff;
    e.name = name ? name : "(unnamed)";
    s.entries.emplace(k, std::move(e));
    s.queue.push_back(k);
}

void update(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.queue.empty() || !device)
        return;
    uint32_t done = 0;
    size_t i = 0;
    for (; i < s.queue.size() && done < kPerFrame; ++i)
    {
        auto found = s.entries.find(s.queue[i]);
        if (found == s.entries.end())
            continue;
        Entry& e = found->second;
        if (record(*device, cmd, e.texture, e.cutoff, e.name.c_str()))
            ++done;
    }
    s.queue.erase(s.queue.begin(), s.queue.begin() + ptrdiff_t(i));
    // Stale entries (textures destroyed or replaced) are dropped once the queue is empty.
    if (s.queue.empty())
        for (auto it = s.entries.begin(); it != s.entries.end();)
        {
            gfx::TextureDesc d;
            it = device->describe(it->second.texture, d) ? std::next(it) : s.entries.erase(it);
        }
}

void prepare()
{
    gfx::Device* const device = bridge::device();
    static bool checked = false;
    if (!device || !makePipelines(*device) || checked)
        return;
    checked = true;
    runCheck(*device);
}

void release()
{
    // The queue and the textures done stay: a texture whose mips were rewritten must not be
    // rewritten again when its material is rebuilt.
    State& s = state();
    s.histogram = s.resolve = s.rewrite = gfx::Pipeline();
}

} // namespace coverage
} // namespace rendvk
