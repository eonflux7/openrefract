// rend-rewrite M2.7, M2.8: static meshes into the queue (Queue/Queue.h). The Vulkan StaticMesh draw
// (Mesh/StaticMeshDraw.inc, included by Geom/StaticMesh.cpp) walks its instances as retail does
// and calls staticMeshQueue for each visible material; this file turns the template's material
// into a material record and the instance into a draw with its lighting inputs. Built into the
// renderer image, where the template types live. Design: docs/rend-rewrite/ (M2.7, M2.8).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/StaticMeshTemplate.h"
#include "../../BF2/RendDX9/Texture.h"

#include "../Queue/Queue.h"
#include "../Scene/Scene.h"
#include "../Texture/Texture.h"

#include <chrono>
#include <cstdio>
#include <cstring>

namespace dice {
namespace hfe {
namespace geom {

namespace {

namespace vkq = ::rendvk::queue;

// The material record of `material` drawn with the technique key `key`, the feature bits a
// StaticMesh draw chooses as retail looks its RaShader up by them: the RaShaderSTM bits under the
// quality mask (0x2 base, 0x4 detail, 0x8 dirt, 0x10 crack, 0x20 parallax detail, 0x40 nbase,
// 0x80 ndetail, 0x100 ncrack, 0x800 alpha test; kStaticMeshShaderBitNames in
// StaticMeshTemplate.cpp), or a fixed technique's 0xF... key. As RaShaderSTM draws them: crack only
// with a per-pixel feature (a normal map or parallax), the alpha the opacity alone when a detail map
// is drawn without the alpha-test permutation, and alpha testing on for alpha modes 1 and 2 (the
// AlphaTest parameter, staticMeshMaterialBindTextures). Parallax detail is drawn as plain detail.
// Leaves (0xF0, RaShaderLeaf) are base with alpha test, both faces; trunks (0xF9 base and detail,
// 0xFA base only, RaShaderTrunkSTMDetail) take their alpha from the opacity alone. Each is lit with
// its shader's model (queue::Lighting).
vkq::Material materialRecord(const StaticMeshMaterial* material, unsigned int key)
{
    const ShaderMaterial* const shader = material->m_shaderMaterial;
    const StaticMeshTemplate* const t = material->m_template;
    const bool alphaTest = material->m_alphaMode == 1u || material->m_alphaMode == 2u;
    vkq::Material m;
    const unsigned int technique = key & 0xFF000000u;
    if (technique == 0xF0000000u || technique == 0xF9000000u || technique == 0xFA000000u)
    {
        // Trees reach the queue: logged once per technique.
        static bool logged[3] = {false, false, false};
        const int kind = technique == 0xF0000000u ? 0 : technique == 0xF9000000u ? 1 : 2;
        if (!logged[kind])
        {
            logged[kind] = true;
            static const char* const kNames[3] = {"leaf", "trunk with detail", "trunk"};
            std::fprintf(stderr, "[rend-vk] queue: static-mesh %s material queued (%s) (logged once)\n", kNames[kind],
                         t->getName().c_str());
            std::fflush(stderr);
        }
    }
    if (technique == 0xF0000000u)
    {
        m.features = vkq::featureBase | vkq::featureAlphaTest | vkq::featureTextureAlpha | vkq::featureTwoSided;
        m.lighting = vkq::Lighting::leaf;
    }
    else if (technique == 0xF9000000u || technique == 0xFA000000u)
    {
        m.features = vkq::featureBase | (technique == 0xF9000000u ? vkq::featureDetail : 0u) |
                     (alphaTest ? vkq::featureAlphaTest : 0u);
        m.lighting = vkq::Lighting::trunk;
    }
    else
    {
        if (key & 0x2u)
            m.features |= vkq::featureBase;
        if (key & (0x4u | 0x20u))
            m.features |= vkq::featureDetail;
        if (key & 0x8u)
            m.features |= vkq::featureDirt;
        if ((key & 0x10u) && (key & (0x20u | 0x40u | 0x80u | 0x100u)))
            m.features |= vkq::featureCrack;
        if (alphaTest)
            m.features |= vkq::featureAlphaTest;
        if (!(m.features & vkq::featureDetail) || (key & 0x800u))
            m.features |= vkq::featureTextureAlpha;
    }

    // The ShaderMaterial's texture slots 1 to 4 (base, detail, dirt, crack) and the uv sets the
    // template gives them (staticMeshMaterialSetupTechnique): set 0 in the base stream, detail,
    // dirt and crack in m_uvStreams[m_streamIndexA, B, C], which hold sets 1 to 5 (Mesh/Mesh.h).
    static const unsigned int kFeature[vkq::kLayerCount] = {
        vkq::featureBase, vkq::featureDetail, vkq::featureDirt, vkq::featureCrack};
    const int sets[vkq::kLayerCount] = {0, t->m_streamIndexA + 1, t->m_streamIndexB + 1, t->m_streamIndexC + 1};
    for (int layer = 0; layer < vkq::kLayerCount; ++layer)
    {
        if (!(m.features & kFeature[layer]))
            continue;
        m.textures[layer] =
            ::rendvk::texture::of(static_cast<const dx9rend::EngineTexture*>(shader->textures[1 + layer]));
        // A layer without a texture (left out at this quality, or not loaded) is not drawn; the base
        // layer stays and reads as the placeholder.
        if (!m.textures[layer] && layer != vkq::layerBase)
            m.features &= ~kFeature[layer];
        m.texcoord[layer] = static_cast<uint8_t>(sets[layer] > 0 ? sets[layer] : 0);
    }
    return m;
}

} // namespace

void staticMeshQueue(StaticMeshMaterial* material, unsigned int key, const float* transform, float opacity,
                     float distance, bool transparent, const dx9rend::EngineTexture* lightmap,
                     const float* lightmapOffset, float lightScale)
{
    if (!material->m_primitiveCount)   // RaShader::draw draws nothing for it
        return;
    uint32_t record = vkq::findMaterial(material, key);
    if (record == vkq::kNoMaterial)
        record = vkq::addMaterial(material, key, materialRecord(material, key));

    vkq::Draw draw;
    draw.geometry = &material->m_template->m_gpuGeometry;
    draw.material = record;
    draw.transform = transform;
    // As RaShader::draw issues it: the material's index start and base vertex, and its primitive
    // count in the template's primitive type (m_dword1F0: 4 list, 5 strip).
    draw.firstIndex = material->m_indexStart;
    draw.vertexOffset = static_cast<int32_t>(material->m_vertexStart);
    draw.strip = material->m_dword1F0 == 5u;
    draw.indexCount = draw.strip ? material->m_primitiveCount + 2u : material->m_primitiveCount * 3u;
    draw.opacity = opacity;
    draw.distance = distance;
    draw.bucket = transparent ? vkq::Bucket::transparent : vkq::Bucket::opaque;
    // The lightmap, for a key with the lightmap bit (0x1) as RaShaderSTM reads it: texture
    // coordinate set m_extraUvCount, the one the template's lightmap stream holds
    // (m_uvStreams[m_extraUvCount - 1], staticMeshMaterialSetupTechnique).
    if (lightmap && (key & 0x1u) && (key & 0xFF000000u) == 0u)
    {
        draw.lightmap = ::rendvk::texture::of(lightmap);
        const int set = material->m_template->m_extraUvCount;
        draw.lightmapSet = static_cast<uint8_t>(set > 0 && set < 6 ? set : 6);  // 6: none (Queue.cpp)
        std::memcpy(draw.lightmapOffset, lightmapOffset, sizeof(draw.lightmapOffset));
    }
    draw.lightScale = lightScale;
    vkq::add(draw);
}

void staticMeshSkip(const char* path, const char* task)
{
    ::rendvk::scene::skip(path, task);
}

double staticMeshWalkClock()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void staticMeshWalkDone(double start)
{
    vkq::addWalkTime("static mesh walk", staticMeshWalkClock() - start);
}

} // namespace geom
} // namespace hfe
} // namespace dice
