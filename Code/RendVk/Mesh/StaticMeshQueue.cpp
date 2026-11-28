// rend-rewrite M2.7, M3.5: static meshes into the queue (Queue/Queue.h). The Vulkan StaticMesh draw
// (Mesh/StaticMeshDraw.inc, included by Geom/StaticMesh.cpp) walks its instances as retail does
// and calls staticMeshQueue for each visible material; this file turns the material into a draw of
// its imported part (Import/StaticMesh.h: the triangle range and the native material instance) with
// the instance's lightmap as its baked inputs. Built into the renderer image, where the template
// types live. Retail layer (README, Rules). Design: docs/rend-rewrite/ (M2.7, M3.5).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/StaticMeshTemplate.h"
#include "../../BF2/Geom/XpLightManager.h"
#include "../../BF2/RendDX9/Texture.h"

#include "../Import/StaticMesh.h"
#include "../Queue/Queue.h"
#include "../Scene/Scene.h"
#include "../Texture/Texture.h"

#include <chrono>
#include <cstdio>
#include <cstring>

namespace dice {
namespace hfe {
namespace geom {

extern LightManager* g_LightManager;  // ModuleGeom.cpp

void staticMeshQueue(StaticMeshMaterial* material, const float* transform, float opacity, float distance,
                     bool transparent, const dx9rend::EngineTexture* lightmap, const float* lightmapOffset)
{
    namespace vkq = ::rendvk::queue;
    namespace retail = ::rendvk::retail;
    retail::refresh();
    const StaticMeshTemplate* const t = material->m_template;
    const retail::StaticPart* const part = retail::staticPart(*t, material);
    if (!part || !part->instance || !part->indexCount)
        return;

    vkq::Draw draw;
    draw.geometry = &t->m_gpuGeometry;
    draw.material = part->instance;
    draw.transform = transform;
    draw.firstIndex = part->firstIndex;
    draw.indexCount = part->indexCount;
    draw.vertexOffset = part->vertexOffset;
    draw.opacity = opacity;
    draw.distance = distance;
    draw.bucket = transparent ? vkq::Bucket::transparent : vkq::Bucket::opaque;
    // The lightmap, read as RaShaderSTM reads it: texture coordinate set m_extraUvCount, the one the
    // template's lightmap stream holds (m_uvStreams[m_extraUvCount - 1],
    // staticMeshMaterialSetupTechnique), placed by the instance's atlas offset. Its channels: red the
    // baked point lights (times the light manager's single-point colour), green the sun's
    // visibility, blue the sky's.
    if (lightmap)
    {
        const int set = t->m_extraUvCount;
        if (set > 0 && set < 8)
        {
            draw.baked.texture = ::rendvk::texture::of(lightmap);
            draw.baked.texcoordSet = static_cast<uint8_t>(set);
            std::memcpy(draw.baked.uvTransform, lightmapOffset, sizeof(draw.baked.uvTransform));
            draw.baked.occlusionChannel = 2;
            draw.baked.shadowChannel = 1;
            if (g_LightManager)
            {
                const Vec3 point = g_LightManager->getSinglePointColor();
                const float lux = ::rendvk::scene::retailLux();
                draw.baked.lightChannel = 0;
                draw.baked.light[0] = point.x * lux;
                draw.baked.light[1] = point.y * lux;
                draw.baked.light[2] = point.z * lux;
            }
        }
    }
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
    ::rendvk::queue::addWalkTime("static mesh walk", staticMeshWalkClock() - start);
}

} // namespace geom
} // namespace hfe
} // namespace dice
