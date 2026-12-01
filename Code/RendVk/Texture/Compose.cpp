// rend-rewrite M4.3: texture composition (Compose.h).
#include "Compose.h"

#include "../D3D9Off/Bridge.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace rendvk {
namespace compose {

namespace {

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("[rend-vk] compose: ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
    va_end(args);
}

// Shaders/compose.slang, CellRecord.
struct CellRecord
{
    uint32_t sources[2];
    uint32_t orientation;
    uint32_t layerMask;
};
static_assert(sizeof(CellRecord) == 16, "CellRecord matches compose.slang");

// Shaders/compose.slang, Push.
struct Push
{
    uint32_t cells;
    uint32_t output;
    uint32_t columns;
    uint32_t rows;
    uint32_t cellSize;
    uint32_t kind;
    uint32_t slices;
    uint32_t layerCount;
    uint32_t layerTable;
    uint32_t sampler;
    uint32_t normals;  // the cosine's normals (bindless 2D); 0: no division
    uint32_t channel;  // the channel divided
    float absent[4];
    float place[4];      // the cosine: this mip's texel (0, 0) world x and z, and its spacing
    float normalMap[4];  // the cosine: normal texture u = x * [0] + [1], v = z * [2] + [3]
    float direction[4];  // the cosine: towards the light
};
static_assert(sizeof(Push) == 112, "Push matches compose.slang");

struct Work
{
    Desc desc;
    std::string name;
    std::vector<Cell> cells;
    gfx::Texture texture;
};

struct State
{
    gfx::Pipeline pipeline;
    std::vector<Work> queue;
};

State& state()
{
    static State s;
    return s;
}

bool same(gfx::Texture a, gfx::Texture b)
{
    return a.index == b.index && a.generation == b.generation;
}

uint32_t slicesOf(const Desc& d)
{
    return d.kind == Kind::weights ? (d.layerCount + 2) / 3 : 1u;
}

const char* refusal(const Desc& d, const Cell* cells)
{
    if (!cells || d.columns == 0 || d.rows == 0)
        return "no cells";
    if (d.cellSize < 4 || (d.cellSize & (d.cellSize - 1)) != 0)
        return "the cell size is not a power of two of at least 4";
    if (d.kind == Kind::weights && (d.layerCount == 0 || d.layerCount > kMaxLayers))
        return "weights need 1 to 8 layers";
    if (uint64_t(d.columns) * d.cellSize > 16384 || uint64_t(d.rows) * d.cellSize > 16384)
        return "larger than 16384 texels";
    return nullptr;
}

void run(gfx::Device& device, gfx::CommandList& cmd, const Work& w)
{
    State& s = state();
    const Desc& d = w.desc;
    const uint32_t count = d.columns * d.rows;
    std::vector<CellRecord> records(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        const Cell& c = w.cells[i];
        records[i].sources[0] = c.sources[0] ? device.descriptor(c.sources[0]) : 0u;
        records[i].sources[1] = c.sources[1] ? device.descriptor(c.sources[1]) : 0u;
        records[i].orientation = c.orientation;
        records[i].layerMask = c.layerMask;
    }
    gfx::BufferDesc cd;
    cd.size = records.size() * sizeof(CellRecord);
    cd.usage = gfx::BufferUsage::storage;
    cd.memory = gfx::Memory::upload;
    cd.name = "compose cells";
    const gfx::Buffer cellBuffer = device.createBuffer(cd);
    if (!cellBuffer)
    {
        logf("%s: the cell table could not be made; the texture stays unfilled", w.name.c_str());
        return;
    }
    std::memcpy(device.mapped(cellBuffer), records.data(), cd.size);

    gfx::SamplerDesc sd;
    sd.addressU = sd.addressV = sd.addressW = gfx::AddressMode::clamp;
    Push push{};
    push.cells = device.descriptor(cellBuffer);
    push.columns = d.columns;
    push.rows = d.rows;
    push.kind = d.kind == Kind::weights ? 1u : 0u;
    push.slices = slicesOf(d);
    push.layerCount = d.layerCount;
    for (uint32_t i = 0; i < d.layerCount && i < kMaxLayers; ++i)
        push.layerTable |= (uint32_t(d.layers[i].source & 1u) << 3 | (d.layers[i].channel & 3u)) << (4 * i);
    push.sampler = device.sampler(sd);
    push.absent[0] = d.absent[0];
    push.absent[1] = d.absent[1];
    push.absent[2] = d.absent[2];
    const Cosine& cos = d.cosine;
    if (d.kind == Kind::colour && cos.normals)
    {
        push.normals = device.descriptor(cos.normals);
        push.channel = cos.channel;
        push.normalMap[0] = 1.0f / (cos.normalsSpacingX * float(cos.normalsColumns));
        push.normalMap[1] = (0.5f - cos.normalsOriginX / cos.normalsSpacingX) / float(cos.normalsColumns);
        push.normalMap[2] = 1.0f / (cos.normalsSpacingZ * float(cos.normalsRows));
        push.normalMap[3] = (0.5f - cos.normalsOriginZ / cos.normalsSpacingZ) / float(cos.normalsRows);
        push.direction[0] = cos.direction[0];
        push.direction[1] = cos.direction[1];
        push.direction[2] = cos.direction[2];
        push.direction[3] = kMinCosine;
    }

    const uint32_t mips = mipLevels(d.cellSize);
    for (uint32_t mip = 0; mip < mips; ++mip)
    {
        const uint32_t cellSize = d.cellSize >> mip;
        const uint32_t blocksX = d.columns * cellSize / 4, blocksY = d.rows * cellSize / 4;
        const uint64_t sliceBytes = uint64_t(blocksX) * blocksY * 8;
        gfx::BufferDesc od;
        od.size = sliceBytes * push.slices;
        od.usage = gfx::BufferUsage::storage;
        od.name = "compose blocks";
        const gfx::Buffer out = device.createBuffer(od);
        if (!out)
        {
            logf("%s: no buffer for mip %u; the texture stays partly unfilled", w.name.c_str(), mip);
            break;
        }
        push.output = device.descriptor(out);
        push.cellSize = cellSize;
        // The cosine's texel centres at this mip: a texel covers 2^mip of mip 0's.
        const float step = float(1u << mip);
        push.place[0] = cos.originX + (0.5f * step - 0.5f) * cos.spacingX;
        push.place[1] = cos.originZ + (0.5f * step - 0.5f) * cos.spacingZ;
        push.place[2] = cos.spacingX * step;
        push.place[3] = cos.spacingZ * step;
        cmd.dispatch(s.pipeline, &push, sizeof(push), (blocksX + 7) / 8, (blocksY + 7) / 8, push.slices, "compose");
        for (uint32_t slice = 0; slice < push.slices; ++slice)
            cmd.copyToTexture(out, slice * sliceBytes, w.texture, mip, slice);
        device.destroy(out);  // once the GPU is done with this frame
    }
    device.destroy(cellBuffer);
}

} // namespace

uint32_t mipLevels(uint32_t cellSize)
{
    uint32_t levels = 1;
    while (cellSize > 4)
    {
        cellSize >>= 1;
        ++levels;
    }
    return levels;
}

uint64_t bytes(const Desc& d)
{
    uint64_t total = 0;
    for (uint32_t mip = 0; mip < mipLevels(d.cellSize); ++mip)
    {
        const uint64_t cell = d.cellSize >> mip;
        total += (d.columns * cell / 4) * (d.rows * cell / 4) * 8;
    }
    return total * slicesOf(d);
}

gfx::Texture compose(const Desc& d, const Cell* cells)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const char* const name = d.name ? d.name : "composed texture";
    if (const char* why = refusal(d, cells))
    {
        logf("%s refused: %s", name, why);
        return gfx::Texture();
    }
    if (!device || !s.pipeline)
    {
        logf("%s: no device or no pipeline", name);
        return gfx::Texture();
    }
    Work w;
    w.desc = d;
    w.name = name;
    w.desc.name = nullptr;
    w.cells.assign(cells, cells + d.columns * d.rows);
    gfx::TextureDesc td;
    td.format = gfx::Format::bc1Unorm;
    td.width = d.columns * d.cellSize;
    td.height = d.rows * d.cellSize;
    td.mipLevels = mipLevels(d.cellSize);
    td.layers = slicesOf(d);
    td.array = d.kind == Kind::weights;
    td.usage = gfx::TextureUsage::sampled | gfx::TextureUsage::copySource;
    td.name = name;
    w.texture = device->createTexture(td);
    if (!w.texture)
    {
        logf("%s: the texture could not be made", name);  // and the layer logged why
        return gfx::Texture();
    }
    const gfx::Texture t = w.texture;
    s.queue.push_back(std::move(w));
    return t;
}

void destroy(gfx::Texture texture)
{
    if (!texture)
        return;
    State& s = state();
    for (size_t i = 0; i < s.queue.size();)
        if (same(s.queue[i].texture, texture))
            s.queue.erase(s.queue.begin() + static_cast<std::ptrdiff_t>(i));
        else
            ++i;
    if (gfx::Device* const device = bridge::device())
        device->destroy(texture);
}

void update(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (s.queue.empty() || !device)
        return;
    for (const Work& w : s.queue)
        run(*device, cmd, w);
    s.queue.clear();
}

namespace {

// The start-up check: two small compositions read back and decoded.
//
// Colour: four cells of 8 texels from an 8x8 source whose quadrants are the greys 0, 85, 170 and
// 255 (collinear, so BC1 holds them to within half a 5:6:5 step; a wrong quadrant is 85 off): oriented as is, swapped and mirrored in u, mirrored in
// v, and absent (white). Each mip's texels must be the quadrant the oriented point falls in; the
// second mip boxes 2x2 source texels. Weights: three cells of 4 texels, four layers from two
// constant sources, all kept, one masked out, and no sources; each must read the normalised
// weights within a 5:6:5 step.
namespace check {

const uint8_t kGreys[4] = {0, 85, 170, 255};

// The source quadrant (0-3, x + 2 y) of a texel centre at (u, v) in a cell, oriented.
int quadrant(float u, float v, uint8_t o)
{
    if (o & kSwap)
        std::swap(u, v);
    if (o & kFlipU)
        u = 1.0f - u;
    if (o & kFlipV)
        v = 1.0f - v;
    return int(u * 2.0f) + 2 * int(v * 2.0f);
}

// Texel (x, y) of BC1 data `blocks`, `width` texels wide, as RGB bytes.
void decode(const uint8_t* blocks, uint32_t width, uint32_t x, uint32_t y, int out[3])
{
    const uint8_t* b = blocks + ((y / 4) * (width / 4) + x / 4) * 8;
    const uint32_t c0 = b[0] | b[1] << 8, c1 = b[2] | b[3] << 8;
    const uint32_t bits = b[4] | b[5] << 8 | b[6] << 16 | uint32_t(b[7]) << 24;
    const uint32_t index = (bits >> (2 * ((y % 4) * 4 + x % 4))) & 3;
    int p[4][3];
    for (int k = 0; k < 2; ++k)
    {
        const uint32_t c = k ? c1 : c0;
        const uint32_t r = c >> 11 & 31, g = c >> 5 & 63, bl = c & 31;
        p[k][0] = int(r << 3 | r >> 2);
        p[k][1] = int(g << 2 | g >> 4);
        p[k][2] = int(bl << 3 | bl >> 2);
    }
    for (int k = 0; k < 3; ++k)
    {
        if (c0 > c1)
        {
            p[2][k] = (2 * p[0][k] + p[1][k] + 1) / 3;
            p[3][k] = (p[0][k] + 2 * p[1][k] + 1) / 3;
        }
        else
        {
            p[2][k] = (p[0][k] + p[1][k]) / 2;
            p[3][k] = 0;
        }
    }
    for (int k = 0; k < 3; ++k)
        out[k] = p[index][k];
}

gfx::Texture source(gfx::Device& device, const uint8_t* texels, uint32_t size, const char* name)
{
    gfx::TextureDesc td;
    td.format = gfx::Format::rgba8Unorm;
    td.width = td.height = size;
    td.name = name;
    const gfx::Texture t = device.createTexture(td);
    if (t)
        device.upload(t, 0, 0, texels);
    return t;
}

bool run(gfx::Device& device)
{
    uint8_t quadrants[8 * 8 * 4];
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 0; x < 8; ++x)
        {
            uint8_t* t = quadrants + (y * 8 + x) * 4;
            t[0] = t[1] = t[2] = kGreys[x / 4 + 2 * (y / 4)];
            t[3] = 255;
        }
    uint8_t w0[4 * 4 * 4], w1[4 * 4 * 4];
    for (int i = 0; i < 16; ++i)
    {
        const uint8_t a[4] = {51, 102, 153, 0}, b[4] = {204, 0, 0, 0};
        std::memcpy(w0 + i * 4, a, 4);
        std::memcpy(w1 + i * 4, b, 4);
    }
    const gfx::Texture q = source(device, quadrants, 8, "compose check: quadrants");
    const gfx::Texture s0 = source(device, w0, 4, "compose check: weights 0");
    const gfx::Texture s1 = source(device, w1, 4, "compose check: weights 1");

    const uint8_t orientations[4] = {0, kSwap | kFlipU, kFlipV, 0};
    Cell colourCells[4];
    for (int i = 0; i < 3; ++i)
    {
        colourCells[i].sources[0] = q;
        colourCells[i].orientation = orientations[i];
    }
    Desc colour;
    colour.name = "compose check: colour";
    colour.columns = 4;
    colour.rows = 1;
    colour.cellSize = 8;
    // Layers 0-2: source 0's blue, green, red (0.6, 0.4, 0.2); layer 3: source 1's red (0.8).
    Desc weights;
    weights.name = "compose check: weights";
    weights.kind = Kind::weights;
    weights.columns = 3;
    weights.rows = 1;
    weights.cellSize = 4;
    weights.layerCount = 4;
    const LayerSource table[4] = {{0, 2}, {0, 1}, {0, 0}, {1, 0}};
    std::copy(table, table + 4, weights.layers);
    Cell weightCells[3];
    for (int i = 0; i < 2; ++i)
    {
        weightCells[i].sources[0] = s0;
        weightCells[i].sources[1] = s1;
    }
    weightCells[1].layerMask = ~2u;
    const float expectedWeights[3][4] = {{0.3f, 0.2f, 0.1f, 0.4f}, {0.375f, 0.0f, 0.125f, 0.5f}, {0, 0, 0, 0}};

    const gfx::Texture c = compose(colour, colourCells);
    const gfx::Texture w = compose(weights, weightCells);
    // Readback: colour mips 0 (32x8) and 1 (16x4), then the weights' two slices (12x4 each).
    const uint64_t c0Bytes = 32 / 4 * 8 / 4 * 8, c1Bytes = 16 / 4 * 4 / 4 * 8, wBytes = 12 / 4 * 4 / 4 * 8;
    gfx::BufferDesc bd;
    bd.size = c0Bytes + c1Bytes + 2 * wBytes;
    bd.memory = gfx::Memory::readback;
    bd.name = "compose check: readback";
    const gfx::Buffer readback = device.createBuffer(bd);
    bool ok = q && s0 && s1 && c && w && readback;
    gfx::CommandList* const cmd = ok ? device.beginFrame() : nullptr;
    if (cmd)
    {
        update(*cmd);
        ok = cmd->copyToBuffer(c, 0, 0, readback, 0) && ok;
        ok = cmd->copyToBuffer(c, 1, 0, readback, c0Bytes) && ok;
        ok = cmd->copyToBuffer(w, 0, 0, readback, c0Bytes + c1Bytes) && ok;
        ok = cmd->copyToBuffer(w, 0, 1, readback, c0Bytes + c1Bytes + wBytes) && ok;
        ok = device.finish() && ok;
    }
    else
        ok = false;

    unsigned mismatches = 0;
    if (ok)
    {
        const uint8_t* data = static_cast<const uint8_t*>(device.mapped(readback));
        for (uint32_t mip = 0; mip < 2; ++mip)
        {
            const uint32_t cell = 8 >> mip, width = 4 * cell;
            const uint8_t* blocks = data + (mip ? c0Bytes : 0);
            for (uint32_t y = 0; y < cell; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    const uint32_t i = x / cell;
                    const int want = i == 3 ? 255
                                            : kGreys[quadrant((x % cell + 0.5f) / cell, (y + 0.5f) / cell,
                                                              orientations[i])];
                    int got[3];
                    decode(blocks, width, x, y, got);
                    if (std::abs(got[0] - want) > 4 || std::abs(got[1] - want) > 4 || std::abs(got[2] - want) > 4)
                    {
                        if (++mismatches <= 4)
                            logf("check: colour mip %u texel %u, %u reads %d, %d, %d; expected %d", mip, x, y, got[0],
                                 got[1], got[2], want);
                    }
                }
        }
        for (uint32_t i = 0; i < 3; ++i)
            for (uint32_t layer = 0; layer < 4; ++layer)
            {
                int got[3];
                decode(data + c0Bytes + c1Bytes + (layer / 3) * wBytes, 12, i * 4 + 1, 2, got);
                const float v = got[layer % 3] / 255.0f;
                if (std::fabs(v - expectedWeights[i][layer]) > 0.035f)
                {
                    if (++mismatches <= 8)
                        logf("check: weights cell %u layer %u reads %.3f; expected %.3f", i, layer, v,
                             expectedWeights[i][layer]);
                }
            }
    }
    destroy(c);
    destroy(w);
    device.destroy(q);
    device.destroy(s0);
    device.destroy(s1);
    device.destroy(readback);
    return ok && mismatches == 0;
}

} // namespace check
} // namespace

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device || s.pipeline)
        return;
    gfx::ComputePipelineDesc cd;
    cd.name = "compose";
    cd.module = "compose";
    cd.entry = "csCompose";
    s.pipeline = device->createComputePipeline(cd);
    if (s.pipeline && check::run(*device))
    {
        logf("check: orientations, absent cells, box mips and masked, normalised weights read back as expected");
        return;
    }
    logf("check FAILED; the composed textures would be wrong, stopping");
    std::abort();
}

void release()
{
    State& s = state();
    s.queue.clear();
    s.pipeline = gfx::Pipeline();
}

} // namespace compose
} // namespace rendvk
