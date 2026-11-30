// rend-rewrite M2.9, M3.10: the terrain's frame for the Vulkan draw (Terrain/Terrain.h). The Vulkan
// world pass (Terrain/TerrainWorldPass.inc, included by Geom/TerrainDraw.cpp) runs the culler and
// the frame values as retail does and calls terrainDrawPatches and terrainDrawRing; this file reads
// the culler's visible list, the patches and the terrain's settings into a terrain::Frame, with the
// surface's instances from the retail import (Import/Terrain.h), and draws it into the
// open scene. Built into the renderer image, where the terrain types live. Design:
// docs/rend-rewrite/ (M2.9, M3.10).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/Geom/QuadPatch.h"

#include "../Ground/Ground.h"
#include "../Import/Terrain.h"
#include "../Scene/Scene.h"
#include "Terrain.h"

#include <cstdio>
#include <cstdlib>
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

// What every draw of the frame shares: the geometry, scales, camera and morph constants, as
// applyFrameConstants and setMorphConstants set them for the effect, and the surface's instances.
void fillCommon(const Terrain& t, vkt::Frame& f)
{
    f.geometry = &t.m_gpuGeometry;
    const ::rendvk::retail::TerrainMaterials materials = ::rendvk::retail::terrainMaterials(t);
    f.patchMaterial = materials.patches;
    f.ringMaterial = materials.ring;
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
}

// A visible patch: its geometry and origin.
vkt::Patch makePatch(QuadPatch& patch)
{
    vkt::Patch p;
    p.geometry = &patch.m_gpuGeometry;
    p.origin[0] = patch.worldXf;
    p.origin[1] = patch.worldZf;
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

bool terrainRetailDraw()
{
    static int retail = -1;
    if (retail < 0)
    {
        const char* env = std::getenv("BF2_REND_VK_RETAIL_TERRAIN");
        retail = env && std::atoi(env) != 0 ? 1 : 0;
        if (retail)
        {
            std::fprintf(stderr, "[rend-vk] terrain: the retail patches and ring draw in place of the ground "
                                 "(BF2_REND_VK_RETAIL_TERRAIN)\n");
            std::fflush(stderr);
        }
    }
    return retail != 0;
}

void terrainDrawGround(Terrain* t)
{
    const ::rendvk::scene::CpuTimer timer("ground draw");
    ::rendvk::gfx::CommandList* const cmd = ::rendvk::scene::commands();
    if (!cmd)
        return;
    ::rendvk::retail::terrainGroundSurfaces(*t);
    ::rendvk::ground::draw(*cmd, ::rendvk::scene::frame(), ::rendvk::scene::view().zoom);
}

void terrainDrawPatches(Terrain* t)
{
    const ::rendvk::scene::CpuTimer timer("terrain walk");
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
        f.patches.push_back(makePatch(*patch));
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
            f.ring.push_back(r);
        }
    vkt::drawRing(*cmd, f);
}

} // namespace geom
} // namespace hfe
} // namespace dice
