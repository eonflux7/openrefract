// rend-rewrite M4.3: the retail import of the terrain's maps; see TerrainMaps.h. Built into the
// renderer image, where the terrain types live.
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/Geom/QuadPatch.h"
#include "../../BF2/RendDX9/Texture.h"

#include "TerrainMaps.h"

#include "../Texture/Compose.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace rendvk {
namespace retail {

namespace {

namespace geom = ::dice::hfe::geom;
namespace dx9rend = ::dice::hfe::dx9rend;
namespace mt = ::rendvk::material::terrain;

constexpr int kRetailLayers = 6;  // two detail maps of three channels

const dx9rend::EngineTexture* engine(void* texture)
{
    return static_cast<const dx9rend::EngineTexture*>(texture);
}

gfx::Texture gpu(void* texture)
{
    return texture::of(engine(texture));
}

uint64_t handle(void* texture)
{
    const gfx::Texture t = gpu(texture);
    return uint64_t(t.index) << 32 | t.generation;
}

// The power of two at or above the widest of the textures, `fallback` with none, at least 4.
uint32_t cellSizeOf(const std::vector<void*>& textures, uint32_t fallback)
{
    uint32_t widest = 0;
    for (void* t : textures)
        if (const dx9rend::EngineTexture* e = engine(t))
            if (gpu(t))
                widest = std::max(widest, std::max(e->width, e->height));
    if (widest == 0)
        widest = fallback;
    uint32_t size = 4;
    while (size < widest)
        size <<= 1;
    return size;
}

// The patch grid: each patch's cell, found from its origin, and the terrain's corner.
struct Grid
{
    int count = 0;           // patches per side
    float patch = 0.0f;      // a patch's width in world units
    float minX = 0.0f, minZ = 0.0f;
    std::vector<const geom::QuadPatch*> cells;  // row after row along z; null where none
};

bool patchGrid(const geom::Terrain& t, Grid& g)
{
    g.count = t.m_patchCount;
    g.patch = static_cast<float>(t.m_patchSize) * t.m_primaryWorldScale.x;
    if (g.count <= 0 || !t.m_patches || !(g.patch > 0.0f))
        return false;
    const int total = g.count * g.count;
    bool first = true;
    for (int i = 0; i < total; ++i)
        if (const geom::QuadPatch* p = t.m_patches[i])
        {
            g.minX = first ? p->worldXf : std::min(g.minX, p->worldXf);
            g.minZ = first ? p->worldZf : std::min(g.minZ, p->worldZf);
            first = false;
        }
    if (first)
        return false;
    g.cells.assign(total, nullptr);
    for (int i = 0; i < total; ++i)
        if (const geom::QuadPatch* p = t.m_patches[i])
        {
            const long c = std::lround((p->worldXf - g.minX) / g.patch);
            const long r = std::lround((p->worldZf - g.minZ) / g.patch);
            if (c < 0 || r < 0 || c >= g.count || r >= g.count || g.cells[r * g.count + c])
            {
                std::fprintf(stderr, "[rend-vk] import: terrain maps: patch %d at %.1f, %.1f is off the grid; left out\n",
                             i, p->worldXf, p->worldZf);
                continue;
            }
            g.cells[r * g.count + c] = p;
        }
    return true;
}

// The ring: per slot, its cell of the 3 by 3 grid around the patches and its orientation.
struct RingSlot
{
    const geom::SurroundingPatch* patch = nullptr;
    int cell = -1;  // row * 3 + column, -1 if its rectangle is not a cell
    uint8_t orientation = 0;
};

// A ring patch's grid point (x, z) lands at world x = x * m00 + z * m10 + m30,
// z = x * m01 + z * m11 + m31 (Terrain.cpp, drawRing), and its texture coordinate is (x, z) over
// the grid's size (generateSurroundingGrid): u and v run along the placement's rows.
RingSlot ringSlot(const geom::Terrain& t, const geom::SurroundingPatch& r, const Grid& g)
{
    RingSlot s;
    s.patch = &r;
    const float span = static_cast<float>(g.count) * g.patch;
    const float n = span / t.m_secondaryWorldScale.x;  // grid steps across the ring patch
    const float* m = r.placement;
    const float du[2] = {n * m[0], n * m[1]}, dv[2] = {n * m[4], n * m[5]};
    const float ox = m[12], oz = m[13];
    const float xs[4] = {ox, ox + du[0], ox + dv[0], ox + du[0] + dv[0]};
    const float zs[4] = {oz, oz + du[1], oz + dv[1], oz + du[1] + dv[1]};
    const float minX = *std::min_element(xs, xs + 4), maxX = *std::max_element(xs, xs + 4);
    const float minZ = *std::min_element(zs, zs + 4), maxZ = *std::max_element(zs, zs + 4);
    const float tol = span * 1e-3f;
    const float col = (minX - (g.minX - span)) / span, row = (minZ - (g.minZ - span)) / span;
    const long c = std::lround(col), w = std::lround(row);
    if (std::fabs(maxX - minX - span) > tol || std::fabs(maxZ - minZ - span) > tol || std::fabs(col - c) > 1e-3f ||
        std::fabs(row - w) > 1e-3f || c < 0 || c > 2 || w < 0 || w > 2 || (c == 1 && w == 1))
        return s;
    s.cell = static_cast<int>(w * 3 + c);
    // The cell's (a, b) along world x and z against the patch's (u, v).
    if (std::fabs(du[0]) >= std::fabs(du[1]))
    {
        // u along x, v along z
        if (du[0] < 0.0f)
            s.orientation |= compose::kFlipU;
        if (dv[1] < 0.0f)
            s.orientation |= compose::kFlipV;
    }
    else
    {
        // u along z, v along x: (u, v) = (b, a), flipped where they run against the axes
        s.orientation |= compose::kSwap;
        if (du[1] < 0.0f)
            s.orientation |= compose::kFlipU;
        if (dv[0] < 0.0f)
            s.orientation |= compose::kFlipV;
    }
    return s;
}

// The layers retail draws on a patch: those it has a layer for, with a detail texture.
uint32_t layerMask(const geom::Terrain& t, const geom::QuadPatch& p)
{
    uint32_t mask = 0;
    for (int layer = 0; layer < kRetailLayers && layer < static_cast<int>(p.detailLayers.size()); ++layer)
        if (p.detailLayers[layer] && layer < static_cast<int>(t.m_detailTextures.size()) && t.m_detailTextures[layer])
            mask |= 1u << layer;
    return mask;
}

mt::Map placed(gfx::Texture texture, float minX, float minZ, float extent, uint32_t texels, float offset)
{
    mt::Map m;
    m.texture = texture;
    m.spacingX = m.spacingZ = extent / static_cast<float>(texels);
    m.originX = minX + offset * m.spacingX;
    m.originZ = minZ + offset * m.spacingZ;
    return m;
}

double megabytes(uint64_t bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

} // namespace

std::vector<uint64_t> terrainMapSources(const geom::Terrain& t)
{
    std::vector<uint64_t> out;
    const int total = t.m_patches && t.m_patchCount > 0 ? t.m_patchCount * t.m_patchCount : 0;
    for (int i = 0; i < total; ++i)
        if (const geom::QuadPatch* p = t.m_patches[i])
        {
            out.push_back(handle(p->colormap));
            out.push_back(handle(p->detailMap[0]));
            out.push_back(handle(p->detailMap[1]));
            out.push_back(handle(p->lowDetailmap));
            out.push_back(handle(p->lightmap));
        }
    for (const geom::SurroundingPatch* r : t.m_surrounding)
        if (r)
        {
            out.push_back(handle(r->colormap));
            out.push_back(handle(r->lowDetailmap));
        }
    return out;
}

void stitchTerrainMaps(const geom::Terrain& t, TerrainMaps& maps)
{
    releaseTerrainMaps(maps);
    maps.sources = terrainMapSources(t);
    Grid g;
    if (!patchGrid(t, g))
    {
        std::fprintf(stderr, "[rend-vk] import: terrain maps: no patch grid; the terrain has no maps\n");
        std::fflush(stderr);
        return;
    }
    const int n = g.count;
    const float span = static_cast<float>(n) * g.patch;

    // Cell sizes: the widest map of each kind, as loaded (the texture quality may have dropped mips).
    std::vector<void*> colours, weights, strengths, lightmaps, ringColours, ringStrengths;
    for (const geom::QuadPatch* p : g.cells)
        if (p)
        {
            colours.push_back(p->colormap);
            weights.push_back(p->detailMap[0]);
            weights.push_back(p->detailMap[1]);
            strengths.push_back(p->lowDetailmap);
            lightmaps.push_back(p->lightmap);
        }
    RingSlot slots[8];
    for (int i = 0; i < 8; ++i)
        if (const geom::SurroundingPatch* r = t.m_surrounding[i])
        {
            slots[i] = ringSlot(t, *r, g);
            if (slots[i].cell < 0)
                std::fprintf(stderr, "[rend-vk] import: terrain maps: ring slot %d does not cover a ring cell; left out\n", i);
            ringColours.push_back(r->colormap);
            ringStrengths.push_back(r->lowDetailmap);
        }

    compose::Desc colour;
    colour.name = "terrain macro colour";
    colour.columns = colour.rows = static_cast<uint32_t>(n);
    colour.cellSize = cellSizeOf(colours, 512);
    compose::Desc strength = colour;
    strength.name = "terrain strengths";
    strength.cellSize = cellSizeOf(strengths, 256);
    compose::Desc lightmap = colour;
    lightmap.name = "terrain baked light";
    lightmap.cellSize = cellSizeOf(lightmaps, 512);
    compose::Desc weight = colour;
    weight.name = "terrain weights";
    weight.kind = compose::Kind::weights;
    weight.cellSize = cellSizeOf(weights, 256);
    weight.layerCount = static_cast<uint32_t>(std::min<size_t>(kRetailLayers, t.m_detailTextures.size()));
    for (uint32_t i = 0; i < weight.layerCount; ++i)
    {
        weight.layers[i].source = static_cast<uint8_t>(i / 3);
        weight.layers[i].channel = static_cast<uint8_t>(2 - i % 3);
    }

    std::vector<compose::Cell> colourCells(n * n), weightCells(n * n), strengthCells(n * n), lightCells(n * n);
    for (int i = 0; i < n * n; ++i)
        if (const geom::QuadPatch* p = g.cells[i])
        {
            colourCells[i].sources[0] = gpu(p->colormap);
            strengthCells[i].sources[0] = gpu(p->lowDetailmap);
            lightCells[i].sources[0] = gpu(p->lightmap);
            weightCells[i].sources[0] = gpu(p->detailMap[0]);
            weightCells[i].sources[1] = gpu(p->detailMap[1]);
            weightCells[i].layerMask = layerMask(t, *p);
        }
    const gfx::Texture colourTexture = compose::compose(colour, colourCells.data());
    const gfx::Texture strengthTexture = compose::compose(strength, strengthCells.data());
    const gfx::Texture lightTexture = compose::compose(lightmap, lightCells.data());
    const gfx::Texture weightTexture =
        weight.layerCount ? compose::compose(weight, weightCells.data()) : gfx::Texture();
    const uint32_t nCells = static_cast<uint32_t>(n);
    maps.colour = placed(colourTexture, g.minX, g.minZ, span, nCells * colour.cellSize, 0.5f);
    maps.strength = placed(strengthTexture, g.minX, g.minZ, span, nCells * strength.cellSize, 0.5f);
    maps.lightmap = placed(lightTexture, g.minX, g.minZ, span, nCells * lightmap.cellSize, 0.0f);
    maps.weights = placed(weightTexture, g.minX, g.minZ, span, nCells * weight.cellSize, 0.5f);
    maps.weightSlices = weightTexture ? (weight.layerCount + 2) / 3 : 0;

    // The ring, 3 by 3 cells of the patches' span; the centre from the patches' maps.
    compose::Desc ringColour;
    ringColour.name = "terrain ring colour";
    ringColour.columns = ringColour.rows = 3;
    ringColour.cellSize = cellSizeOf(ringColours, 512);
    compose::Desc ringStrength = ringColour;
    ringStrength.name = "terrain ring strengths";
    ringStrength.cellSize = cellSizeOf(ringStrengths, 256);
    std::vector<compose::Cell> ringColourCells(9), ringStrengthCells(9);
    ringColourCells[4].sources[0] = colourTexture;
    ringStrengthCells[4].sources[0] = strengthTexture;
    for (const RingSlot& s : slots)
        if (s.patch && s.cell >= 0)
        {
            ringColourCells[s.cell].sources[0] = gpu(s.patch->colormap);
            ringColourCells[s.cell].orientation = s.orientation;
            ringStrengthCells[s.cell].sources[0] = gpu(s.patch->lowDetailmap);
            ringStrengthCells[s.cell].orientation = s.orientation;
        }
    std::string placementLog;
    for (int i = 0; i < 8; ++i)
        if (slots[i].patch && slots[i].cell >= 0)
        {
            char entry[48];
            std::snprintf(entry, sizeof(entry), " %d:cell %d%s%s%s", i, slots[i].cell,
                          slots[i].orientation & compose::kSwap ? " swap" : "",
                          slots[i].orientation & compose::kFlipU ? " flip-u" : "",
                          slots[i].orientation & compose::kFlipV ? " flip-v" : "");
            placementLog += entry;
        }
    std::fprintf(stderr, "[rend-vk] import: terrain maps: ring slots%s\n", placementLog.c_str());
    const gfx::Texture ringColourTexture = compose::compose(ringColour, ringColourCells.data());
    const gfx::Texture ringStrengthTexture = compose::compose(ringStrength, ringStrengthCells.data());
    maps.ringColour = placed(ringColourTexture, g.minX - span, g.minZ - span, 3.0f * span, 3 * ringColour.cellSize, 0.5f);
    maps.ringStrength =
        placed(ringStrengthTexture, g.minX - span, g.minZ - span, 3.0f * span, 3 * ringStrength.cellSize, 0.5f);

    const uint64_t total = compose::bytes(colour) + compose::bytes(strength) + compose::bytes(lightmap) +
                           (weightTexture ? compose::bytes(weight) : 0) + compose::bytes(ringColour) +
                           compose::bytes(ringStrength);
    std::fprintf(stderr,
                 "[rend-vk] import: terrain maps: %d by %d patches of %.0f m; colour %u, weights %u (%u slices), "
                 "strengths %u, baked light %u, ring colour %u, ring strengths %u texels a side; %.1f MB\n",
                 n, n, g.patch, n * colour.cellSize, n * weight.cellSize, maps.weightSlices, n * strength.cellSize,
                 n * lightmap.cellSize, 3 * ringColour.cellSize, 3 * ringStrength.cellSize, megabytes(total));
    std::fflush(stderr);
}

void releaseTerrainMaps(TerrainMaps& maps)
{
    compose::destroy(maps.colour.texture);
    compose::destroy(maps.weights.texture);
    compose::destroy(maps.strength.texture);
    compose::destroy(maps.lightmap.texture);
    compose::destroy(maps.ringColour.texture);
    compose::destroy(maps.ringStrength.texture);
    maps = TerrainMaps();
}

} // namespace retail
} // namespace rendvk
