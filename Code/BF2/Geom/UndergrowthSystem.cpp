// Owns undergrowth resources, settings, and wind state.
// Loading and rendering are implemented in the companion translation units.

#ifdef BF2_IMAGE_RENDDX9

#include "UndergrowthSystem.h"

#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
#include "../Platform/X87Compat.h"
#endif
#include "../Physics/Heightmap.h"
#include "../Physics/HeightmapCluster.h"
#include "../RendDX9/RendDX9Base.h"
#include "../RendDX9/ShaderParameter.h"
#include "../RendDX9/Texture.h"
#include "../RendDX9/TextureAtlas/TextureAtlas.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"

#include <cmath>
#include <cstddef>
#include <new>
#include <vector>

namespace dice {
namespace hfe {

namespace dx9rend {
// BufferManager.cpp - declared per TU, as the other clients do.
extern void* g_bufferManager;                                              // dword_1023B978
void* createVertexBuffer(void* bufferManager, unsigned int count, unsigned int stride,
                         const std::string& name, unsigned int usage);
void* bufferManagerCreateIndexBuffer(unsigned int count, unsigned int usage,
                                     unsigned int format);
void  vertexBufferRelease(void* wrapper);                                  // --ref, sub_10014510, free
void  indexBufferRelease(void* wrapper);                                   // --ref, sub_10014300, free
}

namespace geom {

namespace {

// sub_1000ED40, __stdcall(value, low, high), read at the instruction level:
//     fld low ; fld high ; fld value
//     fcomi st, st(1) ; fcmovnb st, st(1)      value >= high  -> high   (CF clear; NaN keeps value)
//     fcomi st, st(2) ; fcmovb  st, st(2)      below low, OR unordered -> low
// An unordered compare sets CF, so a NaN comes back as the LOW bound.
float clampRange(float value, float low, float high)
{
    float v = value;
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
    // [CHOSEN, not recovered] FCOMI signals invalid for quiet NaNs as well.
    if (bf2x87::greaterEqual(bf2x87::Real(v), bf2x87::Real(high)))
        v = high;
    if (!bf2x87::greaterEqual(bf2x87::Real(v), bf2x87::Real(low)))
        v = low;
#else
    if (v >= high)
        v = high;
    if (!(v >= low))
        v = low;
#endif
    return v;
}

// A shader parameter slot's release as clear() inlines it: release through vtable +0x08, then null.
void releaseParameter(dx9rend::ShaderParameter*& parameter)
{
    if (parameter)
    {
        parameter->release();                                                // vtable +0x08
        parameter = 0;
    }
}

void destroyParameter(dx9rend::ShaderParameter* parameter)
{
    if (parameter)
        parameter->release();
}

template <typename T>
void retireVector(std::vector<T>& values)
{
    // Destroy elements and release storage before replacing the member with an empty vector.
    typedef std::vector<T> Vector;
    values.~Vector();
    new (&values) Vector();
}

world::IHeightmapCluster* heightmapCluster()
{
    // `g_hfeClassManager->getSingleton(std::string("HeightmapCluster"))`, unchecked, as at every
    // shipped site in this class. The cluster is BF2.exe's; its interface slots match in both
    // flavours (the HemiMapManager precedent), so the calls below are typed.
    return static_cast<world::IHeightmapCluster*>(static_cast<void*>(
        classManager->getSingleton(renddx9abi::HostString("HeightmapCluster"))));
}

} // anonymous namespace


#include "UndergrowthShared.inc"  // the object, small slots and density queries (M5.6)



// (through the deleting destructor 0x10151FB0, slot +0x70). The body: clear() if loaded,
// then the atlas deleted. Everything after that is the member destruction the compiler generated, in
// reverse declaration order - written out here in that order: the stat, the two
// plain vectors, the material vector, the 27 parameters from +0xD4 down to +0x6C (including +0x78,
// which clear() never releases) and the effect, then the atlas texture, and the path string last.
// None of these member releases nulls its slot.

// PE 0x1014B340
UndergrowthSystem::~UndergrowthSystem()
{
    if (m_loaded)
        clear();

    dx9rend::TextureAtlas* const atlas = m_atlas;
    if (atlas)
    {
        dx9rend::textureAtlasDtor(atlas);
        ::renddx9abi::engineFree(atlas);
    }

    reinterpret_cast<dx9rend::QueueProfiler*>(&m_profilerStat)->~QueueProfiler();

    retireVector(m_drawOrder);                                              // +0x2E4
    retireVector(m_visibleCells);                                           // +0x2D4
    retireVector(m_materials);                                              // +0xF8

    destroyParameter(m_paramShadowTrapMatrix);
    destroyParameter(m_paramShadowProjMatrix);
    destroyParameter(m_paramShadowMap);
    destroyParameter(m_paramCameraToWater);
    destroyParameter(m_paramTransparencyX8);
    destroyParameter(m_paramAlphaRef);
    destroyParameter(m_paramPointLightColor);
    destroyParameter(m_paramPointLightPosAtten);
    destroyParameter(m_paramWaterFogColor);
    destroyParameter(m_paramWaterFogRange);
    destroyParameter(m_paramAmbientIlluminationRange);
    destroyParameter(m_paramFogColor);
    destroyParameter(m_paramFogRange);
    destroyParameter(m_paramStaticPointColor);
    destroyParameter(m_paramGIColor);
    destroyParameter(m_paramSunColor);
    destroyParameter(m_paramFadeAndHeightScaleOffset);
    destroyParameter(m_paramSwayOffset);
    destroyParameter(m_paramCameraPos);
    destroyParameter(m_paramTerrainTexCoordScaleAndOffset);
    destroyParameter(m_paramPosOffsetAndScale);
    destroyParameter(m_paramWorldView);
    destroyParameter(m_paramWorldViewProjection);
    destroyParameter(m_param078);
    destroyParameter(m_paramTexLayer2);
    destroyParameter(m_paramTexLayer1);
    destroyParameter(m_paramTexLayer0);
    if (m_effect)
        dx9rend::effectRelease(m_effect);                                    // +0x68, vtable +0x08

    dx9rend::EngineTexture* const atlasTexture = m_atlasTexture;
    if (atlasTexture && --atlasTexture->refCount == 0)                        // +0x64
    {
        dx9rend::textureDtor(atlasTexture);
        ::renddx9abi::engineFree(atlasTexture);
    }
    // m_levelPath's destructor follows as the last member; m_materials' finds the vector empty.
}





// Releases level resources and clears cells, patches, density data, and material storage.
// Keeps the destructor-only +0x78 handle. Fog range is released twice, with the second
// release seeing null; water fog color is released before water fog range.

// PE 0x1014AF90
void UndergrowthSystem::clear()
{
    dx9rend::EngineTexture* const atlasTexture = m_atlasTexture;             // +0x64
    if (atlasTexture)
    {
        if (--atlasTexture->refCount == 0)
        {
            dx9rend::textureDtor(atlasTexture);
            ::renddx9abi::engineFree(atlasTexture);
        }
        m_atlasTexture = 0;
    }
    if (m_effect)                                                            // +0x68
    {
        dx9rend::effectRelease(m_effect);
        m_effect = 0;
    }
    releaseParameter(m_paramTexLayer0);                                      // +0x6C
    releaseParameter(m_paramTexLayer1);                                      // +0x70
    releaseParameter(m_paramTexLayer2);                                      // +0x74  (+0x78 skipped)
    releaseParameter(m_paramWorldViewProjection);                            // +0x7C
    releaseParameter(m_paramWorldView);                                      // +0x80
    releaseParameter(m_paramPosOffsetAndScale);                              // +0x84
    releaseParameter(m_paramTerrainTexCoordScaleAndOffset);                  // +0x88
    releaseParameter(m_paramCameraPos);                                      // +0x8C
    releaseParameter(m_paramSwayOffset);                                     // +0x90
    releaseParameter(m_paramFadeAndHeightScaleOffset);                       // +0x94
    releaseParameter(m_paramSunColor);                                       // +0x98
    releaseParameter(m_paramGIColor);                                        // +0x9C
    releaseParameter(m_paramStaticPointColor);                               // +0xA0
    releaseParameter(m_paramFogRange);                                       // +0xA4
    releaseParameter(m_paramFogColor);                                       // +0xA8
    releaseParameter(m_paramFogRange);                                       // +0xA4 again
    releaseParameter(m_paramAmbientIlluminationRange);                       // +0xAC
    releaseParameter(m_paramWaterFogColor);                                  // +0xB4 before
    releaseParameter(m_paramWaterFogRange);                                  // +0xB0
    releaseParameter(m_paramPointLightPosAtten);                             // +0xB8
    releaseParameter(m_paramPointLightColor);                                // +0xBC
    releaseParameter(m_paramAlphaRef);                                       // +0xC0
    releaseParameter(m_paramTransparencyX8);                                 // +0xC4
    releaseParameter(m_paramCameraToWater);                                  // +0xC8
    releaseParameter(m_paramShadowMap);                                      // +0xCC
    releaseParameter(m_paramShadowProjMatrix);                               // +0xD0
    releaseParameter(m_paramShadowTrapMatrix);                               // +0xD4

    delete[] m_cells;                                                        // sub_1005F370(p - 4)
    m_cells = 0;
    delete[] m_patches;                                                      // (3)
    m_patches = 0;
    delete[] m_densityMap;                                                   // sub_1005F370, unguarded
    m_densityMap = 0;
    m_patchCount = 0;

    retireVector(m_materials);                                              // +0xF8, freed

    m_patchVertexCount = 0;
    m_patchIndexCount = 0;
    m_loaded = false;
}

// PE 0x10146310. The patch record's destructor: the vertex buffer (+0x10), then the index buffer.
UndergrowthPatch::~UndergrowthPatch()
{
    if (vertexBuffer)
        dx9rend::vertexBufferRelease(vertexBuffer);                          // --ref, sub_10014510
    if (indexBuffer)
        dx9rend::indexBufferRelease(indexBuffer);                            // --ref, sub_10014300
}



// +0x18, only a loaded system reloads - through the virtual isLoaded and load, the
// non-virtual clear in between, and the patch rebuild at the scaled view distance. In a game nothing
// writes m_levelPath (only load's dead editor arm does), so this hands load an empty path - as shipped.
// PE 0x1014B300
void UndergrowthSystem::reload()
{
    if (!isLoaded())
        return;
    clear();
    load(m_levelPath);                                                       // its own member, by ref
    rebuildPatches(true, m_viewDistanceScale * m_viewDistance);              // (1, ...)
}

// +0x1C, the level-unload sweep's call: clear, then hand every distinct atlas page back
// to the TextureManager's cache. The atlas itself survives (its entries emptied).
// PE 0x1014B280
void UndergrowthSystem::unload()
{
    clear();
    if (!m_atlas)
        return;
    std::vector<dx9rend::EngineTexture*> pages;
    dx9rend::textureAtlasCollectPages(m_atlas, pages);
    dx9rend::textureAtlasReleaseAll(m_atlas);
    for (unsigned int i = 0; i < pages.size(); ++i)
        dx9rend::textureManagerEvictFromCache(pages[i]);
}



// +0x40, simpleShaderEnable. Only a change does anything; on a loaded system every
// patch gets NEW buffers - the vertex stride follows the shader (24 bytes simple, 16 full) - and the
// patches are rebuilt at the scaled view distance.
// PE 0x10148E90
void UndergrowthSystem::setSimpleShaderEnable(bool enable)
{
    if (m_simpleShaderEnable == enable)
        return;
    m_simpleShaderEnable = enable;
    if (!m_loaded)
        return;

    const unsigned int stride = 8u * (enable ? 1u : 0u) + 16u;
    for (unsigned int i = 0; i < m_patchCount; ++i)
    {
        UndergrowthPatch& patch = m_patches[i];
        if (patch.vertexBuffer)
            dx9rend::vertexBufferRelease(patch.vertexBuffer);
        if (patch.indexBuffer)
            dx9rend::indexBufferRelease(patch.indexBuffer);
        patch.vertexBuffer = dx9rend::createVertexBuffer(dx9rend::g_bufferManager,
                                                         m_patchVertexCount, stride,
                                                         std::string("UndergrowthSystem"), 8u);
        patch.indexBuffer = dx9rend::bufferManagerCreateIndexBuffer(m_patchIndexCount, 8u,
                                                                    101u);  // D3DFMT_INDEX16
        if (patch.cell)
        {
            patch.cell->patch = 0;
            patch.cell = 0;
        }
    }
    rebuildPatches(true, m_viewDistanceScale * m_viewDistance);              // (1, ...)
}



} // namespace geom
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
