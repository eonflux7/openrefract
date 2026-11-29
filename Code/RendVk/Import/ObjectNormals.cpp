// rend-rewrite M3.12: object-space normal maps converted to tangent space; see ObjectNormals.h.
// Built into the renderer image, where the texture type lives.
#include "../../BF2/RendDX9/Texture.h"
#include "../../RendDX9Abi/ThunkAbi.h"

#include "ObjectNormals.h"

#include "../D3D9Off/Bridge.h"
#include "../Gfx/Device.h"
#include "../Texture/Formats.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace rendvk {
namespace retail {
namespace normals {

namespace {

namespace dx9rend = ::dice::hfe::dx9rend;

// How far, in texels, the converted normals are spread past the covered texels.
constexpr int kDilation = 8;

// How much better a mirror must fit a triangle than none, in the sum of four cosines (a mean of 0.1),
// so that near ties stay unmirrored. [CHOSEN] from the vanilla soldiers' fits.
constexpr float kMirrorMargin = 0.4f;

// A conversion in use.
struct Entry
{
    const dx9rend::EngineTexture* source = nullptr;
    gfx::Texture image;   // the source image it was made from
    gfx::Texture result;
    uint32_t width = 0, height = 0;
    std::string label;  // the map's path, for logs
    std::set<const void*> owners;
    std::set<const void*> checked;  // owners whose mesh was compared with the conversion
    std::shared_ptr<struct Job> job;  // the conversion, while it runs
    bool failed = false;              // until the source gets a new image
};

std::vector<Entry>& entries()
{
    static std::vector<Entry> e;
    return e;
}

bool same(gfx::Texture a, gfx::Texture b)
{
    return a.index == b.index && a.generation == b.generation;
}

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("[rend-vk] normals: ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
    va_end(args);
}

struct Vec3
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

Vec3 make(float x, float y, float z)
{
    Vec3 v;
    v.x = x;
    v.y = y;
    v.z = z;
    return v;
}

float dot(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 cross(const Vec3& a, const Vec3& b)
{
    return make(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

Vec3 normalize(const Vec3& v)
{
    const float l = std::sqrt(dot(v, v));
    return l > 0.0f ? make(v.x / l, v.y / l, v.z / l) : v;
}

// Reads `bytes` of level 0 of `texture` back from the GPU, as a texture lock does.
bool readBack(gfx::Texture texture, uint64_t bytes, std::vector<unsigned char>& out)
{
    gfx::Device* const device = bridge::device();
    if (!device)
        return false;
    gfx::BufferDesc bd;
    bd.size = bytes;
    bd.memory = gfx::Memory::readback;
    bd.name = "normal map readback";
    const gfx::Buffer readback = device->createBuffer(bd);
    if (!readback)
        return false;
    bridge::endPass();
    gfx::CommandList* const cmd = device->beginFrame();
    bool ok = cmd && cmd->copyToBuffer(texture, 0, 0, readback) && device->finish();
    if (ok)
    {
        out.resize(static_cast<size_t>(bytes));
        std::memcpy(out.data(), device->mapped(readback), static_cast<size_t>(bytes));
    }
    device->destroy(readback);
    return ok;
}

// The four colours of a BC1-style colour block, 0..255 per channel (red, green, blue); `four`
// forces the four-colour mode, as BC2 and BC3 always use it.
void colourPalette(const unsigned char* block, bool four, unsigned char palette[4][3])
{
    const uint16_t c0 = static_cast<uint16_t>(block[0] | (block[1] << 8));
    const uint16_t c1 = static_cast<uint16_t>(block[2] | (block[3] << 8));
    const auto expand = [](uint16_t c, unsigned char out[3]) {
        out[0] = static_cast<unsigned char>(((c >> 11) & 31) * 255 / 31);
        out[1] = static_cast<unsigned char>(((c >> 5) & 63) * 255 / 63);
        out[2] = static_cast<unsigned char>((c & 31) * 255 / 31);
    };
    expand(c0, palette[0]);
    expand(c1, palette[1]);
    for (int i = 0; i < 3; ++i)
    {
        if (four || c0 > c1)
        {
            palette[2][i] = static_cast<unsigned char>((2 * palette[0][i] + palette[1][i]) / 3);
            palette[3][i] = static_cast<unsigned char>((palette[0][i] + 2 * palette[1][i]) / 3);
        }
        else
        {
            palette[2][i] = static_cast<unsigned char>((palette[0][i] + palette[1][i]) / 2);
            palette[3][i] = 0;
        }
    }
}

// Decodes level 0 into unit normals (the colour's red, green and blue as x, y, z in -1..1).
bool decode(gfx::Format format, const std::vector<unsigned char>& data, uint32_t w, uint32_t h, std::vector<Vec3>& out)
{
    out.assign(size_t(w) * h, Vec3());
    const auto put = [&](uint32_t x, uint32_t y, unsigned r, unsigned g, unsigned b) {
        if (x < w && y < h)
            out[size_t(y) * w + x] =
                normalize(make(r / 127.5f - 1.0f, g / 127.5f - 1.0f, b / 127.5f - 1.0f));
    };
    switch (format)
    {
    case gfx::Format::bc1Unorm:
    case gfx::Format::bc1Srgb:
    case gfx::Format::bc2Unorm:
    case gfx::Format::bc2Srgb:
    case gfx::Format::bc3Unorm:
    case gfx::Format::bc3Srgb:
    {
        const bool bc1 = format == gfx::Format::bc1Unorm || format == gfx::Format::bc1Srgb;
        const size_t blockBytes = bc1 ? 8 : 16;
        const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
        if (data.size() < size_t(bw) * bh * blockBytes)
            return false;
        for (uint32_t by = 0; by < bh; ++by)
            for (uint32_t bx = 0; bx < bw; ++bx)
            {
                const unsigned char* block = &data[(size_t(by) * bw + bx) * blockBytes];
                if (!bc1)
                    block += 8;  // the alpha half
                unsigned char palette[4][3];
                colourPalette(block, !bc1, palette);
                const uint32_t bits = uint32_t(block[4]) | (uint32_t(block[5]) << 8) | (uint32_t(block[6]) << 16) |
                                      (uint32_t(block[7]) << 24);
                for (uint32_t i = 0; i < 16; ++i)
                {
                    const unsigned char* const c = palette[(bits >> (2 * i)) & 3];
                    put(bx * 4 + (i & 3), by * 4 + (i >> 2), c[0], c[1], c[2]);
                }
            }
        return true;
    }
    case gfx::Format::bgra8Unorm:
    case gfx::Format::bgra8Srgb:
    case gfx::Format::rgba8Unorm:
    case gfx::Format::rgba8Srgb:
    {
        if (data.size() < size_t(w) * h * 4)
            return false;
        const bool bgra = format == gfx::Format::bgra8Unorm || format == gfx::Format::bgra8Srgb;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x)
            {
                const unsigned char* const p = &data[(size_t(y) * w + x) * 4];
                put(x, y, bgra ? p[2] : p[0], p[1], bgra ? p[0] : p[2]);
            }
        return true;
    }
    default:
        return false;
    }
}

// The converted normals of one mesh: per texel the sum of the tangent-space normals the covering
// triangles give it, and how many did.
struct Bake
{
    std::vector<Vec3> sum;
    std::vector<uint16_t> count;
    uint32_t covered = 0;
    uint32_t flipped = 0;   // texels whose normal pointed into the surface (z below 0), clamped
    uint32_t noTangent = 0; // texels in a triangle without a usable tangent frame, left uncovered
    uint32_t mirrors[4] = {0, 0, 0, 0};  // triangles converted with no mirror, and mirrored in x, y, z
};

// `v` mirrored across axis m - 1 (x, y, z); unchanged for m = 0.
Vec3 mirrored(Vec3 v, int m)
{
    if (m == 1)
        v.x = -v.x;
    else if (m == 2)
        v.y = -v.y;
    else if (m == 3)
        v.z = -v.z;
    return v;
}

void bake(const Mesh& mesh, const std::vector<Vec3>& source, uint32_t w, uint32_t h, Bake& out)
{
    out.sum.assign(size_t(w) * h, Vec3());
    out.count.assign(size_t(w) * h, 0);
    const auto vec = [](const float* p) { return make(p[0], p[1], p[2]); };
    for (uint32_t r = 0; r < mesh.rangeCount; ++r)
    {
        const lod::Range& range = mesh.ranges[r];
        if (range.firstIndex + range.indexCount > mesh.indexCount)
            continue;
        for (uint32_t i = 0; i + 2 < range.indexCount; i += 3)
        {
            uint32_t v[3];
            bool valid = true;
            for (int k = 0; k < 3; ++k)
            {
                v[k] = uint32_t(int32_t(mesh.indices[range.firstIndex + i + k]) + range.vertexOffset);
                valid = valid && v[k] < mesh.vertexCount;
            }
            if (!valid)
                continue;
            float px[3], py[3];
            for (int k = 0; k < 3; ++k)
            {
                px[k] = mesh.texcoords[v[k] * 2] * float(w);
                py[k] = mesh.texcoords[v[k] * 2 + 1] * float(h);
            }
            const float area = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
            if (std::fabs(area) < 1e-8f)
                continue;
            const float eps = -1e-4f * std::fabs(area);
            const int x0 = std::max(0, int(std::floor(std::min({px[0], px[1], px[2]}) - 0.5f)));
            const int x1 = std::min(int(w) - 1, int(std::ceil(std::max({px[0], px[1], px[2]}) - 0.5f)));
            const int y0 = std::max(0, int(std::floor(std::min({py[0], py[1], py[2]}) - 0.5f)));
            const int y1 = std::min(int(h) - 1, int(std::ceil(std::max({py[0], py[1], py[2]}) - 0.5f)));
            const Vec3 n[3] = {vec(&mesh.normals[v[0] * 3]), vec(&mesh.normals[v[1] * 3]), vec(&mesh.normals[v[2] * 3])};
            const Vec3 t[3] = {vec(&mesh.tangents[v[0] * 4]), vec(&mesh.tangents[v[1] * 4]), vec(&mesh.tangents[v[2] * 4])};
            const float sign = mesh.tangents[v[0] * 4 + 3] < 0.0f ? -1.0f : 1.0f;
            // Mirrored geometry samples the texels of the side the map was made for, so its object-space
            // normals are mirrored too: vanilla's skins share texels between copies mirrored across x
            // (the arms) and some across y or z (pouches and straps). A triangle takes the mirror that
            // fits its vertex normals, at the vertices and the centre, by kMirrorMargin better than none.
            int mirror = 0;
            {
                const auto at = [&](float fx, float fy) -> const Vec3& {
                    const int sx = std::min(int(w) - 1, std::max(0, int(std::floor(fx))));
                    const int sy = std::min(int(h) - 1, std::max(0, int(std::floor(fy))));
                    return source[size_t(sy) * w + size_t(sx)];
                };
                const Vec3 centre = at((px[0] + px[1] + px[2]) / 3.0f, (py[0] + py[1] + py[2]) / 3.0f);
                const Vec3 mean = normalize(make(n[0].x + n[1].x + n[2].x, n[0].y + n[1].y + n[2].y, n[0].z + n[1].z + n[2].z));
                float fits[4];
                for (int m = 0; m < 4; ++m)
                {
                    fits[m] = dot(mirrored(centre, m), mean);
                    for (int k = 0; k < 3; ++k)
                        fits[m] += dot(mirrored(at(px[k], py[k]), m), normalize(n[k]));
                }
                float best = fits[0] + kMirrorMargin;
                for (int m = 1; m < 4; ++m)
                    if (fits[m] > best)
                    {
                        best = fits[m];
                        mirror = m;
                    }
                ++out.mirrors[mirror];
            }
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                {
                    const float cx = float(x) + 0.5f, cy = float(y) + 0.5f;
                    // Barycentrics from the edge functions, signed by the triangle's winding.
                    float b[3];
                    b[0] = ((px[1] - cx) * (py[2] - cy) - (px[2] - cx) * (py[1] - cy));
                    b[1] = ((px[2] - cx) * (py[0] - cy) - (px[0] - cx) * (py[2] - cy));
                    b[2] = ((px[0] - cx) * (py[1] - cy) - (px[1] - cx) * (py[0] - cy));
                    if (area < 0.0f)
                        for (float& e : b)
                            e = -e;
                    if (b[0] < eps || b[1] < eps || b[2] < eps)
                        continue;
                    const float inv = 1.0f / std::fabs(area);
                    for (float& e : b)
                        e *= inv;
                    const Vec3 N = normalize(make(b[0] * n[0].x + b[1] * n[1].x + b[2] * n[2].x,
                                                  b[0] * n[0].y + b[1] * n[1].y + b[2] * n[2].y,
                                                  b[0] * n[0].z + b[1] * n[1].z + b[2] * n[2].z));
                    Vec3 T = make(b[0] * t[0].x + b[1] * t[1].x + b[2] * t[2].x, b[0] * t[0].y + b[1] * t[1].y + b[2] * t[2].y,
                                  b[0] * t[0].z + b[1] * t[1].z + b[2] * t[2].z);
                    const float along = dot(N, T);
                    T = make(T.x - N.x * along, T.y - N.y * along, T.z - N.z * along);
                    const size_t texel = size_t(y) * w + x;
                    if (dot(N, N) < 0.5f || dot(T, T) < 1e-8f)
                    {
                        ++out.noTangent;
                        continue;
                    }
                    T = normalize(T);
                    const Vec3 B = cross(N, T);
                    const Vec3 o = mirrored(source[texel], mirror);
                    Vec3 ts = make(dot(o, T), sign * dot(o, B), dot(o, N));
                    if (ts.z < 0.0f)
                    {
                        ++out.flipped;
                        ts.z = 0.0f;
                    }
                    ts = normalize(ts);
                    Vec3& s = out.sum[texel];
                    s.x += ts.x;
                    s.y += ts.y;
                    s.z += ts.z;
                    if (out.count[texel]++ == 0)
                        ++out.covered;
                }
        }
    }
}

// The baked normals per texel, the covered ones averaged and normalized, the others spread from
// their covered neighbours kDilation texels out and flat (0, 0, 1) beyond.
std::vector<Vec3> resolve(const Bake& b, uint32_t w, uint32_t h)
{
    std::vector<Vec3> out(size_t(w) * h, make(0.0f, 0.0f, 1.0f));
    std::vector<unsigned char> done(size_t(w) * h, 0);
    for (size_t i = 0; i < out.size(); ++i)
        if (b.count[i])
        {
            out[i] = normalize(b.sum[i]);
            done[i] = 1;
        }
    std::vector<unsigned char> next;
    for (int pass = 0; pass < kDilation; ++pass)
    {
        next = done;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x)
            {
                const size_t i = size_t(y) * w + x;
                if (done[i])
                    continue;
                Vec3 s;
                int n = 0;
                const int dx[4] = {-1, 1, 0, 0}, dy[4] = {0, 0, -1, 1};
                for (int k = 0; k < 4; ++k)
                {
                    const int nx = int(x) + dx[k], ny = int(y) + dy[k];
                    if (nx < 0 || ny < 0 || nx >= int(w) || ny >= int(h))
                        continue;
                    const size_t j = size_t(ny) * w + size_t(nx);
                    if (!done[j])
                        continue;
                    s.x += out[j].x;
                    s.y += out[j].y;
                    s.z += out[j].z;
                    ++n;
                }
                if (n)
                {
                    out[i] = normalize(s);
                    next[i] = 1;
                }
            }
        done.swap(next);
    }
    return out;
}

unsigned char unorm8(float v)
{
    v = v * 0.5f + 0.5f;
    v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    return static_cast<unsigned char>(std::floor(v * 255.0f + 0.5f));
}

// One BC4 block of 16 values: the two endpoints (max, min, so the eight-value mode) and a 3-bit
// index per texel, texel 0 in the lowest bits.
void bc4(const unsigned char values[16], unsigned char out[8])
{
    unsigned char lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i)
    {
        lo = std::min(lo, values[i]);
        hi = std::max(hi, values[i]);
    }
    out[0] = hi;
    out[1] = lo;
    uint64_t bits = 0;
    if (hi > lo)
    {
        for (int i = 0; i < 16; ++i)
        {
            // Step k from the top endpoint: 0 is index 0 (hi), 7 is index 1 (lo), the rest k + 1.
            const int k = int(std::floor((float(hi - values[i]) * 7.0f) / float(hi - lo) + 0.5f));
            const uint64_t index = k == 0 ? 0 : k == 7 ? 1 : uint64_t(k + 1);
            bits |= index << (3 * i);
        }
    }
    for (int i = 0; i < 6; ++i)
        out[2 + i] = static_cast<unsigned char>(bits >> (8 * i));
}

// Encodes a level of normals as BC5: x in the first channel, y in the second.
std::vector<unsigned char> bc5(const std::vector<Vec3>& level, uint32_t w, uint32_t h)
{
    const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    std::vector<unsigned char> out(size_t(bw) * bh * 16);
    for (uint32_t by = 0; by < bh; ++by)
        for (uint32_t bx = 0; bx < bw; ++bx)
        {
            unsigned char xs[16], ys[16];
            for (uint32_t i = 0; i < 16; ++i)
            {
                const uint32_t x = std::min(bx * 4 + (i & 3), w - 1);
                const uint32_t y = std::min(by * 4 + (i >> 2), h - 1);
                const Vec3& n = level[size_t(y) * w + x];
                xs[i] = unorm8(n.x);
                ys[i] = unorm8(n.y);
            }
            unsigned char* const block = &out[(size_t(by) * bw + bx) * 16];
            bc4(xs, block);
            bc4(ys, block + 8);
        }
    return out;
}

// The next smaller level: each texel the normalized mean of up to four.
std::vector<Vec3> halve(const std::vector<Vec3>& level, uint32_t w, uint32_t h, uint32_t& nw, uint32_t& nh)
{
    nw = std::max(w / 2, 1u);
    nh = std::max(h / 2, 1u);
    std::vector<Vec3> out(size_t(nw) * nh);
    for (uint32_t y = 0; y < nh; ++y)
        for (uint32_t x = 0; x < nw; ++x)
        {
            Vec3 s;
            for (uint32_t k = 0; k < 4; ++k)
            {
                const uint32_t sx = std::min(x * 2 + (k & 1), w - 1), sy = std::min(y * 2 + (k >> 1), h - 1);
                const Vec3& n = level[size_t(sy) * w + sx];
                s.x += n.x;
                s.y += n.y;
                s.z += n.z;
            }
            out[size_t(y) * nw + x] = normalize(s);
        }
    return out;
}

// The CPU work of a conversion or a check, run on a worker thread. Everything it reads is its own
// copy, so the template and the source texture may go while it runs; its result is then dropped.
struct Job
{
    // In.
    gfx::Format format = gfx::Format::undefined;
    std::vector<unsigned char> source;  // the map's level 0 as the GPU holds it
    uint32_t width = 0, height = 0;
    std::vector<float> normals, tangents, texcoords;
    std::vector<uint16_t> indices;
    std::vector<lod::Range> ranges;
    std::string label, meshName;
    std::vector<unsigned char> used;  // a check: level 0 of the conversion in use, BC5
    // Out.
    std::vector<std::vector<unsigned char>> levels;  // a conversion: BC5, largest first
    Bake stats;
    bool ok = false;
    double ms = 0.0;
    std::atomic<bool> done{false};
};

Mesh view(const Job& j)
{
    Mesh m;
    m.normals = j.normals.data();
    m.tangents = j.tangents.data();
    m.texcoords = j.texcoords.data();
    m.vertexCount = static_cast<uint32_t>(j.normals.size() / 3);
    m.indices = j.indices.data();
    m.indexCount = static_cast<uint32_t>(j.indices.size());
    m.ranges = j.ranges.data();
    m.rangeCount = static_cast<uint32_t>(j.ranges.size());
    m.name = j.meshName.c_str();
    return m;
}

// A job with copies of `mesh`'s arrays.
std::shared_ptr<Job> makeJob(const Mesh& mesh, const char* label)
{
    std::shared_ptr<Job> j = std::make_shared<Job>();
    j->normals.assign(mesh.normals, mesh.normals + size_t(mesh.vertexCount) * 3);
    j->tangents.assign(mesh.tangents, mesh.tangents + size_t(mesh.vertexCount) * 4);
    j->texcoords.assign(mesh.texcoords, mesh.texcoords + size_t(mesh.vertexCount) * 2);
    j->indices.assign(mesh.indices, mesh.indices + mesh.indexCount);
    j->ranges.assign(mesh.ranges, mesh.ranges + mesh.rangeCount);
    j->label = label;
    j->meshName = mesh.name ? mesh.name : "?";
    return j;
}

// Reads the source's level 0 back into the job; logs and answers false when it cannot.
bool readSource(const dx9rend::EngineTexture* source, Job& j)
{
    gfx::Swizzle swizzle;
    if (!texture::loadFormat(source->format, j.format, swizzle))
    {
        logf("%s: format %u cannot be read; no normal map", j.label.c_str(), source->format);
        return false;
    }
    j.width = source->width;
    j.height = source->height;
    const uint64_t bytes = texture::mipBytes(j.format, j.width, j.height, 1);
    if (!bytes || !readBack(source->gpuTexture, bytes, j.source))
    {
        logf("%s: the readback failed; no normal map", j.label.c_str());
        return false;
    }
    return true;
}

// Runs `work` on its own thread; the job lives as long as the thread needs it.
void launch(const std::shared_ptr<Job>& job, void (*work)(Job&))
{
    std::thread([job, work]() { work(*job); }).detach();
}

// The conversion: the tangent-space normals over the job's mesh, spread past the covered texels, and
// their BC5 mip chain.
void convert(Job& j)
{
    const auto started = std::chrono::steady_clock::now();
    std::vector<Vec3> normals;
    if (decode(j.format, j.source, j.width, j.height, normals))
    {
        bake(view(j), normals, j.width, j.height, j.stats);
        std::vector<Vec3> level = resolve(j.stats, j.width, j.height);
        std::vector<Vec3>().swap(normals);
        std::vector<Vec3>().swap(j.stats.sum);
        uint32_t lw = j.width, lh = j.height;
        for (;;)
        {
            j.levels.push_back(bc5(level, lw, lh));
            if (lw == 1 && lh == 1)
                break;
            uint32_t nw, nh;
            level = halve(level, lw, lh, nw, nh);
            lw = nw;
            lh = nh;
        }
        j.ok = true;
    }
    else
        logf("%s: format %u is not decoded here; no normal map", j.label.c_str(), static_cast<unsigned>(j.format));
    j.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    j.done = true;
}

// A check: converts over the job's mesh and compares, over the texels it covers, with the conversion
// in use (decoded from BC5), and logs how far they differ.
void compare(Job& j)
{
    std::vector<Vec3> source;
    if (!decode(j.format, j.source, j.width, j.height, source))
    {
        j.done = true;
        return;
    }
    Bake b;
    bake(view(j), source, j.width, j.height, b);
    const uint32_t bw = (j.width + 3) / 4;
    const auto channel = [](const unsigned char* block, uint32_t i) {
        const unsigned char e0 = block[0], e1 = block[1];
        uint64_t bits = 0;
        for (int k = 0; k < 6; ++k)
            bits |= uint64_t(block[2 + k]) << (8 * k);
        const uint32_t index = uint32_t(bits >> (3 * i)) & 7;
        float v;
        if (index == 0)
            v = e0;
        else if (index == 1)
            v = e1;
        else if (e0 > e1)
            v = (float(8 - index) * e0 + float(index - 1) * e1) / 7.0f;
        else if (index < 6)
            v = (float(6 - index) * e0 + float(index - 1) * e1) / 5.0f;
        else
            v = index == 6 ? 0.0f : 255.0f;
        return v / 127.5f - 1.0f;
    };
    double sumAngle = 0.0;
    float maxAngle = 0.0f;
    uint32_t within5 = 0, n = 0;
    for (uint32_t y = 0; y < j.height; ++y)
        for (uint32_t x = 0; x < j.width; ++x)
        {
            const size_t i = size_t(y) * j.width + x;
            if (!b.count[i])
                continue;
            const unsigned char* const block = &j.used[(size_t(y / 4) * bw + x / 4) * 16];
            const uint32_t k = (y & 3) * 4 + (x & 3);
            const float ux = channel(block, k), uy = channel(block + 8, k);
            const Vec3 used = make(ux, uy, std::sqrt(std::max(0.0f, 1.0f - ux * ux - uy * uy)));
            const Vec3 mine = normalize(b.sum[i]);
            const float c = std::max(-1.0f, std::min(1.0f, dot(normalize(used), mine)));
            const float angle = std::acos(c) * 57.29578f;
            sumAngle += angle;
            maxAngle = std::max(maxAngle, angle);
            within5 += angle <= 5.0f ? 1u : 0u;
            ++n;
        }
    logf("%s shared by %s: %u texels compared, mean %.2f deg, max %.1f deg, %.1f%% within 5 deg",
         j.label.c_str(), j.meshName.c_str(), n, n ? sumAngle / n : 0.0, maxAngle,
         n ? 100.0 * within5 / n : 0.0);
    j.done = true;
}

} // namespace

gfx::Texture tangentSpace(const dx9rend::EngineTexture* source, const Mesh& mesh, const void* owner)
{
    if (!source || !source->gpuTexture || !mesh.normals || !mesh.tangents || !mesh.texcoords)
        return gfx::Texture();
    const char* const label = mesh.map ? mesh.map : "?";
    std::vector<Entry>& all = entries();
    Entry* e = nullptr;
    for (Entry& it : all)
        if (it.source == source)
            e = &it;
    if (e && !same(e->image, source->gpuTexture))
    {
        // The source got a new image: convert again, from this mesh.
        if (gfx::Device* const device = bridge::device())
            device->destroy(e->result);
        const std::set<const void*> owners = e->owners;
        *e = Entry();
        e->source = source;
        e->owners = owners;
    }
    else if (e)
    {
        e->owners.insert(owner);
        if (e->result && !e->checked.count(owner))
        {
            e->checked.insert(owner);
            const std::shared_ptr<Job> job = makeJob(mesh, label);
            const uint64_t bytes = texture::mipBytes(gfx::Format::bc5Unorm, e->width, e->height, 1);
            if (readSource(source, *job) && readBack(e->result, bytes, job->used))
                launch(job, compare);
        }
        return e->result;  // null while the conversion runs, or after it failed
    }
    if (!e)
    {
        all.push_back(Entry());
        e = &all.back();
        e->source = source;
    }
    e->image = source->gpuTexture;
    e->label = label;
    e->owners.insert(owner);
    e->checked.insert(owner);
    const std::shared_ptr<Job> job = makeJob(mesh, label);
    if (!readSource(source, *job))
    {
        e->failed = true;
        return gfx::Texture();
    }
    e->width = job->width;
    e->height = job->height;
    e->job = job;
    launch(job, convert);
    return gfx::Texture();
}

bool poll()
{
    gfx::Device* const device = bridge::device();
    bool any = false;
    for (Entry& e : entries())
    {
        if (!e.job || !e.job->done)
            continue;
        const std::shared_ptr<Job> j = e.job;
        e.job.reset();
        if (!j->ok || !device)
        {
            e.failed = true;
            continue;
        }
        gfx::TextureDesc desc;
        desc.type = gfx::TextureType::tex2D;
        desc.format = gfx::Format::bc5Unorm;
        // copySource: a later mesh's check reads it back.
        desc.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::copySource;
        desc.width = j->width;
        desc.height = j->height;
        desc.mipLevels = static_cast<uint32_t>(j->levels.size());
        const std::string name = j->label + " (tangent space)";
        desc.name = name.c_str();
        e.result = device->createTexture(desc);
        if (!e.result)
        {
            logf("%s: the converted texture could not be made", j->label.c_str());
            e.failed = true;
            continue;
        }
        for (uint32_t m = 0; m < desc.mipLevels; ++m)
            device->upload(e.result, m, 0, j->levels[m].data());
        const Bake& b = j->stats;
        logf("%s (%ux%u) for %s: %.1f%% of texels covered, %u pointed inwards, %u without a tangent frame; "
             "triangles mirrored in x, y, z: %u, %u, %u of %u; %.1f ms on a worker",
             j->label.c_str(), j->width, j->height, j->meshName.c_str(),
             100.0 * b.covered / (double(j->width) * j->height), b.flipped, b.noTangent, b.mirrors[1], b.mirrors[2],
             b.mirrors[3], b.mirrors[0] + b.mirrors[1] + b.mirrors[2] + b.mirrors[3], j->ms);
        any = true;
    }
    return any;
}

void release(const void* owner)
{
    std::vector<Entry>& all = entries();
    for (size_t i = 0; i < all.size();)
    {
        Entry& e = all[i];
        e.owners.erase(owner);
        e.checked.erase(owner);
        if (!e.owners.empty())
        {
            ++i;
            continue;
        }
        if (gfx::Device* const device = bridge::device())
            device->destroy(e.result);
        all.erase(all.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

} // namespace normals
} // namespace retail
} // namespace rendvk
