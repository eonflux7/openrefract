// rend-rewrite M2.9: the terrain's frame for the Vulkan draw (Terrain/Terrain.h). The Vulkan
// world pass (Terrain/TerrainWorldPass.inc, included by Geom/TerrainDraw.cpp) runs the culler and
// the frame values as retail does and calls terrainDrawPatches and terrainDrawRing; this file reads
// the culler's visible list, the patches and the terrain's settings into a terrain::Frame and draws
// it into the open scene. Built into the renderer image, where the terrain types live. Design:
// docs/rend-rewrite/ (M2.9).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/Geom/QuadPatch.h"

#include "../Queue/Queue.h"
#include "../Scene/Scene.h"
#include "../Texture/Texture.h"
#include "Terrain.h"

#include <cstring>
#include <vector>

namespace dice {
namespace hfe {
namespace geom {

namespace {

namespace vkt = ::rendvk::terrain;

vkt::Frame& frame()
{
    static vkt::Frame f;
    return f;
}

::rendvk::gfx::Texture gpu(void* texture)
{
    return ::rendvk::texture::of(static_cast<const dx9rend::EngineTexture*>(texture));
}

// The LOD-table lookup every patch draw makes (QuadPatch.cpp's lodStart / lodCount): the 400-byte
// record's rows of 16 crack masks, starts in row `lod`, counts in row `lod + 3`.
unsigned int lodStart(const TerrainCullerNode* node)
{
    return reinterpret_cast<const unsigned int*>(node->lodTable)[node->crackMask + 16 * node->lod];
}

unsigned int lodCount(const TerrainCullerNode* node)
{
    return reinterpret_cast<const unsigned int*>(node->lodTable)[node->crackMask + 16 * (node->lod + 3)];
}

// What every draw of the frame shares: the geometry, scales, camera, morph constants, tiling and
// detail textures, as applyFrameConstants and setMorphConstants set them for the effect.
void fillCommon(const Terrain& t, vkt::Frame& f)
{
    f.geometry = &t.m_gpuGeometry;
    f.compact = t.m_compactVertices != 0;
    f.halfFloatRing = t.m_halfFloatSurrounding != 0;
    const Vec3& p = t.m_primaryWorldScale;
    const Vec3& s = t.m_secondaryWorldScale;
    f.primaryScale[0] = p.x;
    f.primaryScale[1] = p.y;
    f.primaryScale[2] = p.z;
    f.secondaryScale[0] = s.x;
    f.secondaryScale[1] = s.y;
    f.secondaryScale[2] = s.z;
    f.patchSize = static_cast<uint32_t>(t.m_patchSize);
    std::memcpy(f.camera, t.m_cameraPosition, sizeof(f.camera));

    // setMorphConstants per LOD: morphdeltaselector one-hot times the height scale, the LOD's
    // nearfarmorphlimits pair, and morphdeltaadder, which exists only for version 0x1A content. The
    // adder is a float3[3] parameter: the effect takes the twelve floats packed, three to an
    // element, as D3DX lays out the parameter's value.
    const float py = p.y;
    const bool adders = t.m_rawHasVersion && t.m_rawVersion >= 0x1Au;
    for (int lod = 0; lod < 3; ++lod)
    {
        f.morphLimits[lod][0] = t.m_morphLimits[2 * lod];
        f.morphLimits[lod][1] = t.m_morphLimits[2 * lod + 1];
        for (int i = 0; i < 4; ++i)
            f.morphSelector[lod][i] = static_cast<float>(lod == i) * py;
        float adder[12] = {};
        if (adders)
        {
            adder[2] = py;
            if (lod == 0)
            {
                adder[6] = py;
                adder[10] = py;
            }
            else if (lod == 1)
            {
                adder[4] = py;
                adder[10] = py;
            }
            else
            {
                adder[6] = py;
                adder[9] = py;
            }
        }
        for (int border = 0; border < 3; ++border)
        {
            f.morphAdder[lod][border][0] = adder[3 * border];
            f.morphAdder[lod][border][1] = adder[3 * border + 1];
            f.morphAdder[lod][border][2] = adder[3 * border + 2];
            f.morphAdder[lod][border][3] = 0.0f;
        }
    }

    // fartextiling, and the ring's stfartextiling (a quarter of the secondary scale per patch).
    const float farTop = t.m_lowQualityB == 0 ? t.m_farTopTilingHi : t.m_farTopTilingLow;
    f.farTiling[0] = t.m_farSideTiling.x;
    f.farTiling[1] = t.m_farSideTiling.y;
    f.farTiling[2] = farTop;
    f.farTiling[3] = t.m_farYOffset;
    const double patches = static_cast<double>(t.m_patchCount);
    const double quarter = s.x * 0.25;
    f.ringFarTiling[0] = static_cast<float>(patches * t.m_farSideTiling.x / quarter);
    f.ringFarTiling[1] = t.m_farSideTiling.y;
    f.ringFarTiling[2] = static_cast<float>(patches * farTop / quarter);
    f.ringFarTiling[3] = t.m_farYOffset;

    f.lowDetailTexture = gpu(t.m_lowDetailTexture);
    for (int i = 0; i < vkt::kDetailLayers; ++i)
    {
        vkt::DetailTexture& d = f.details[i];
        d = vkt::DetailTexture();
        const TerrainDetailTexture* const record =
            i < static_cast<int>(t.m_detailTextures.size()) ? t.m_detailTextures[i] : 0;
        if (!record)
            continue;
        d.texture = gpu(record->texture);
        d.side = gpu(record->sideTexture);
        d.planeMap = record->planeMap != 0;
        d.tiling[0] = record->sideTiling.x;
        d.tiling[1] = record->sideTiling.y;
        d.tiling[2] = record->topTiling;
        d.tiling[3] = record->yOffset;
    }
}

// A visible patch: its geometry, origin and textures, and the detail layers drawFinal would draw
// on its LOD-0 nodes (none at low terrain quality; not the debug-hidden one; layer 6, retail's
// underwater pass, is the water's).
vkt::Patch makePatch(const Terrain& t, QuadPatch& patch)
{
    vkt::Patch p;
    p.geometry = &patch.m_gpuGeometry;
    p.origin[0] = patch.worldXf;
    p.origin[1] = patch.worldZf;
    p.colormap = gpu(patch.colormap);
    p.lightmap = gpu(patch.lightmap);
    p.lowDetail = gpu(patch.lowDetailmap);
    p.detail[0] = gpu(patch.detailMap[0]);
    p.detail[1] = gpu(patch.detailMap[1]);
    if (!t.m_lowQualityB)
        for (int layer = 0; layer < vkt::kDetailLayers && layer < static_cast<int>(patch.detailLayers.size()); ++layer)
            if (patch.detailLayers[layer] && layer != t.m_hiddenDetailLayer &&
                layer < static_cast<int>(t.m_detailTextures.size()) && t.m_detailTextures[layer])
                p.layers |= 1u << layer;
    return p;
}

void addRange(vkt::Frame& f, uint32_t patch, int lod, unsigned int start, unsigned int count)
{
    if (static_cast<int>(count) <= 0)
        return;
    vkt::Range r;
    r.patch = patch;
    r.lod = static_cast<uint32_t>(lod);
    r.firstIndex = start;
    r.indexCount = count / 3 * 3;
    f.ranges.push_back(r);
}

} // anonymous namespace

void terrainSkip(const char* path, const char* task)
{
    ::rendvk::scene::skip(path, task);
}

void terrainDrawPatches(Terrain* t)
{
    const ::rendvk::queue::WalkTimer timer("terrain walk");
    ::rendvk::gfx::CommandList* const cmd = ::rendvk::scene::commands();
    if (!cmd)
        return;
    vkt::Frame& f = frame();
    f.patches.clear();
    f.ranges.clear();
    fillCommon(*t, f);

    // Per patch, its run of visible nodes as QuadPatch::draw walks them: with m_mergeDrawRanges
    // ("TerrainLightmap") contiguous ranges of one LOD merge into one draw, else each node draws.
    std::vector<TerrainCullerNode*>* const list = t->m_culler->visiblePatches();
    TerrainCullerNode** it = list->data();
    TerrainCullerNode** const end = list->data() + list->size();
    while (it != end)
    {
        QuadPatch* const patch = (*it)->patch;
        if (!patch)
        {
            ++it;
            continue;
        }
        const uint32_t index = static_cast<uint32_t>(f.patches.size());
        f.patches.push_back(makePatch(*t, *patch));
        if (t->m_mergeDrawRanges == 0)
        {
            for (; it != end && (*it)->patch == patch; ++it)
                addRange(f, index, (*it)->lod, lodStart(*it), lodCount(*it));
            continue;
        }
        while (it != end && (*it)->patch == patch)
        {
            const TerrainCullerNode* const node = *it;
            const int lod = node->lod;
            unsigned int start = lodStart(node);
            unsigned int count = lodCount(node);
            ++it;
            bool flushed = false;
            while (it != end)
            {
                const TerrainCullerNode* const next = *it;
                if (next->patch != patch)
                    break;
                const unsigned int nextStart = lodStart(next);
                const unsigned int nextCount = lodCount(next);
                if (lod != next->lod || nextStart != start + count)
                {
                    if (lod != next->lod || nextCount + nextStart != start)
                    {
                        addRange(f, index, lod, start, count);
                        flushed = true;
                        break;
                    }
                    start -= nextCount;
                }
                count += nextCount;
                ++it;
            }
            if (!flushed)
                addRange(f, index, lod, start, count);
        }
    }
    vkt::drawPatches(*cmd, f);
}

void terrainDrawRing(Terrain* t)
{
    ::rendvk::gfx::CommandList* const cmd = ::rendvk::scene::commands();
    if (!cmd)
        return;
    vkt::Frame& f = frame();
    f.ring.clear();
    fillCommon(*t, f);
    // Terrain::drawSurrounding's order: the corner slots, then the sides; each patch as
    // SurroundingPatch::draw, when visible.
    for (int pass = 0; pass < 2; ++pass)
        for (int s = pass; s < 8; s += 2)
        {
            SurroundingPatch* const ring = t->m_surrounding[s];
            if (!ring || !ring->isVisible(0))
                continue;
            vkt::RingPatch r;
            r.geometry = &ring->m_gpuGeometry;
            r.corner = ring->isCorner != 0;
            std::memcpy(r.placement, ring->placement, sizeof(r.placement));
            r.colormap = gpu(ring->colormap);
            r.lowDetail = gpu(ring->lowDetailmap);
            f.ring.push_back(r);
        }
    vkt::drawRing(*cmd, f);
}

} // namespace geom
} // namespace hfe
} // namespace dice
