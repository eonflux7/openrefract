// rend-rewrite M2.7, M3.5, M3.6, M5.2: static meshes in the GPU scene (GpuScene/GpuScene.h). The
// static mesh's sync (Mesh/StaticMeshDraw.inc, included by Geom/StaticMesh.cpp) keeps retail's
// switches and calls staticMeshHandOver for an instance retail would draw; this file hands the
// instance's state to the scene in the scene's terms: the template's scene mesh
// (Import/StaticMesh.h), the variant of its geom and lod, the world matrix copied from the transform
// the object pushed, the base opacity, the lightmap as its baked inputs and its object's cull. Built into the renderer image, where
// the template types live. Retail layer (README, Rules). Design: docs/rend-rewrite/ (M2.7, M3.5,
// M3.6).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/StaticMesh.h"
#include "../../BF2/Geom/StaticMeshTemplate.h"
#include "../../BF2/Geom/XpLightManager.h"
#include "../../BF2/RendDX9/Texture.h"

#include "../GpuScene/GpuScene.h"
#include "../Import/StaticMesh.h"
#include "../Scene/Scene.h"
#include "../Texture/Texture.h"

#include <cstring>

namespace dice {
namespace hfe {
namespace geom {

extern LightManager* g_LightManager;  // ModuleGeom.cpp

namespace {

// The lightmap as RaShaderSTM reads it: texture coordinate set m_extraUvCount, the one the
// template's lightmap stream holds (m_uvStreams[m_extraUvCount - 1],
// staticMeshMaterialSetupTechnique), placed by the instance's atlas offset (the four words
// staticMeshStoreLightMapOffset stores). Its channels: red the baked point lights (times the light
// manager's single-point colour), green the sun's visibility, blue the sky's.
::rendvk::gpuscene::Baked lightmapInputs(const StaticMesh& mesh, const StaticMeshTemplate& t)
{
    ::rendvk::gpuscene::Baked baked;
    const dx9rend::EngineTexture* const lightmap = reinterpret_cast<const dx9rend::EngineTexture*>(mesh.m_dword26C);
    const int set = t.m_extraUvCount;
    if (!lightmap || set <= 0 || set >= 8)
        return baked;
    baked.texture = ::rendvk::texture::of(lightmap);
    baked.texcoordSet = static_cast<uint8_t>(set);
    baked.uvTransform[0] = mesh.m_float270;
    baked.uvTransform[1] = mesh.m_float274;
    std::memcpy(&baked.uvTransform[2], &mesh.m_dword278, sizeof(float));
    std::memcpy(&baked.uvTransform[3], &mesh.m_dword27C, sizeof(float));
    baked.occlusionChannel = 2;
    baked.shadowChannel = 1;
    if (g_LightManager)
    {
        const Vec3 point = g_LightManager->getSinglePointColor();
        const float lux = ::rendvk::scene::retailLux();
        baked.lightChannel = 0;
        baked.light[0] = point.x * lux;
        baked.light[1] = point.y * lux;
        baked.light[2] = point.z * lux;
    }
    return baked;
}

} // namespace

::rendvk::gpuscene::InstanceId staticMeshHandOver(StaticMesh* mesh, const ::rendvk::gpuscene::Cull& cull)
{
    namespace gs = ::rendvk::gpuscene;
    namespace retail = ::rendvk::retail;
    static bool lightsLogged = false;
    if (!lightsLogged)
    {
        lightsLogged = true;
        ::rendvk::scene::skip("StaticMesh point lights (per-object gather)", "M6");
    }

    retail::refresh();
    const StaticMeshTemplate* const t = static_cast<const StaticMeshTemplate*>(mesh->m_template);
    const gs::MeshId sceneMesh = t->m_import.mesh;
    if (!gs::alive(sceneMesh))
        return gs::InstanceId();
    // The geom and the lod setGeom and setLod hold: lod 0 with its generated levels unless the
    // engine chose a lod (setLod's flag), which is drawn as authored (M3.8).
    const uint32_t variant = retail::staticVariant(*t, mesh->m_dword314, mesh->m_dword318, mesh->m_byte357 != 0);
    if (variant == ~0u)
        return gs::InstanceId();
    const float* const transform = mesh->m_transform->m;
    const float opacity = mesh->m_float28;
    const gs::Baked baked = lightmapInputs(*mesh, *t);

    retail::StaticInstance& instance = mesh->m_scene;
    if (!gs::alive(instance.id))
    {
        gs::InstanceDesc desc;
        desc.mesh = sceneMesh;
        desc.variant = variant;
        desc.transform = transform;
        desc.opacity = opacity;
        desc.baked = baked;
        desc.cull = cull;
        // Statics are part of the ground's world: the ground's decals reach them (M5.8).
        desc.worldDecals = true;
        instance.id = gs::addInstance(desc);
        return instance.id;
    }
    gs::setTransform(instance.id, transform);
    gs::setVariant(instance.id, variant);
    gs::setOpacity(instance.id, opacity);
    gs::setBaked(instance.id, baked);
    gs::setCull(instance.id, cull);
    gs::setHidden(instance.id, false);
    return instance.id;
}

void staticMeshSkip(const char* path, const char* task)
{
    ::rendvk::scene::skip(path, task);
}

} // namespace geom
} // namespace hfe
} // namespace dice
