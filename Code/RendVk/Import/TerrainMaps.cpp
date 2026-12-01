// rend-rewrite M4.3: the retail import of the terrain's maps; see TerrainMaps.h. Built into the
// renderer image, where the terrain types live.
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/RendDX9/Texture.h"

#include "TerrainFile.h"
#include "TerrainHeights.h"
#include "TerrainMaps.h"
#include "../Heightfield/Heightfield.h"
#include "../Scene/Scene.h"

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
    std::vector<const TerrainFilePatch*> cells;  // row after row along z; null where none
};

bool patchGrid(const geom::Terrain& t, Grid& g)
{
    g.count = t.m_patchCount;
    g.patch = static_cast<float>(t.m_patchSize) * t.m_primaryWorldScale.x;
    const TerrainFile* const f = t.m_vkFile;
    if (g.count <= 0 || !f || f->patches.empty() || !(g.patch > 0.0f))
        return false;
    const int total = g.count * g.count;
    bool first = true;
    for (const TerrainFilePatch& p : f->patches)
    {
        g.minX = first ? p.worldX : std::min(g.minX, p.worldX);
        g.minZ = first ? p.worldZ : std::min(g.minZ, p.worldZ);
        first = false;
    }
    g.cells.assign(total, nullptr);
    for (size_t i = 0; i < f->patches.size(); ++i)
    {
        const TerrainFilePatch& p = f->patches[i];
        const long c = std::lround((p.worldX - g.minX) / g.patch);
        const long r = std::lround((p.worldZ - g.minZ) / g.patch);
        if (c < 0 || r < 0 || c >= g.count || r >= g.count || g.cells[r * g.count + c])
        {
            std::fprintf(stderr, "[rend-vk] import: terrain maps: patch %zu at %.1f, %.1f is off the grid; left out\n",
                         i, p.worldX, p.worldZ);
            continue;
        }
        g.cells[r * g.count + c] = &p;
    }
    return true;
}

// The ring: per slot, its cell of the 3 by 3 grid around the patches and its orientation.
struct RingSlot
{
    const TerrainFileRing* patch = nullptr;
    int cell = -1;  // row * 3 + column, -1 if its rectangle is not a cell
    uint8_t orientation = 0;
};

// A ring patch's grid point (x, z) lands at world x = x * m00 + z * m10 + m30,
// z = x * m01 + z * m11 + m31 (Terrain.cpp, drawRing), and its texture coordinate is (x, z) over
// the grid's size (generateSurroundingGrid): u and v run along the placement's rows.
RingSlot ringSlot(const geom::Terrain& t, const TerrainFileRing& r, const Grid& g)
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
uint32_t layerMask(const geom::Terrain& t, const TerrainFilePatch& p)
{
    uint32_t mask = 0;
    for (int layer = 0; layer < kRetailLayers && layer < static_cast<int>(t.m_detailTextures.size()); ++layer)
        if ((p.layers & (1u << layer)) && t.m_detailTextures[layer])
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
    const TerrainFile* const f = t.m_vkFile;
    if (!f)
        return out;
    for (const TerrainFilePatch& p : f->patches)
    {
        out.push_back(handle(p.colormap));
        out.push_back(handle(p.detailMap[0]));
        out.push_back(handle(p.detailMap[1]));
        out.push_back(handle(p.lowDetailmap));
        out.push_back(handle(p.lightmap));
    }
    for (const TerrainFileRing& r : f->ring)
        if (r.present)
        {
            out.push_back(handle(r.colormap));
            out.push_back(handle(r.lowDetailmap));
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
    for (const TerrainFilePatch* p : g.cells)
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
        if (const TerrainFileRing* r = t.m_vkFile->ring[i].present ? &t.m_vkFile->ring[i] : nullptr)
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
    // The lightmaps' green is the sun's visibility times its cosine on the ground (M6.1): the native
    // terrain's baked shadow is the visibility alone, so the cosine against the primary heightmap's
    // normals is divided out (M6.6).
    lightmap.cosine.channel = 1;
    const heightfield::Region* const heights = heightfield::region(kPrimaryRegion);
    const scene::Light sun = scene::readLighting().light;
    float towards[3] = {-sun.sunDirection[0], -sun.sunDirection[1], -sun.sunDirection[2]};
    const float length = std::sqrt(towards[0] * towards[0] + towards[1] * towards[1] + towards[2] * towards[2]);
    if (heights && heights->normals && length > 1e-6f)
    {
        compose::Cosine& c = lightmap.cosine;
        c.normals = heights->normals;
        c.normalsOriginX = heights->desc.originX;
        c.normalsOriginZ = heights->desc.originZ;
        c.normalsSpacingX = heights->desc.spacingX;
        c.normalsSpacingZ = heights->desc.spacingZ;
        c.normalsColumns = heights->desc.columns;
        c.normalsRows = heights->desc.rows;
        c.originX = g.minX;
        c.originZ = g.minZ;
        c.spacingX = c.spacingZ = span / static_cast<float>(static_cast<uint32_t>(n) * lightmap.cellSize);
        for (int i = 0; i < 3; ++i)
            c.direction[i] = towards[i] / length;
        std::fprintf(stderr, "[rend-vk] import: terrain maps: the baked sun's cosine divided out (sun towards %.2f %.2f %.2f)\n",
                     c.direction[0], c.direction[1], c.direction[2]);
    }
    else
        std::fprintf(stderr, "[rend-vk] import: terrain maps: no %s; the baked sun keeps its cosine\n",
                     heights && heights->normals ? "sun" : "primary heightmap");
    std::fflush(stderr);
    compose::Desc weight = colour;
    weight.name = "terrain weights";
    weight.kind = compose::Kind::weights;
    weight.cellSize = cellSizeOf(weights, 256);
    // At low terrain quality the surface has no layers (Import/Terrain.h): no weights are built.
    weight.layerCount =
        t.m_lowQualityB ? 0u : static_cast<uint32_t>(std::min<size_t>(kRetailLayers, t.m_detailTextures.size()));
    for (uint32_t i = 0; i < weight.layerCount; ++i)
    {
        weight.layers[i].source = static_cast<uint8_t>(i / 3);
        weight.layers[i].channel = static_cast<uint8_t>(2 - i % 3);
    }

    std::vector<compose::Cell> colourCells(n * n), weightCells(n * n), strengthCells(n * n), lightCells(n * n);
    for (int i = 0; i < n * n; ++i)
        if (const TerrainFilePatch* p = g.cells[i])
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
