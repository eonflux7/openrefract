// rend-rewrite M3.12, M5.2: skinned meshes in the GPU scene (GpuScene/GpuScene.h). The skinned
// mesh's sync (Mesh/SkinnedMeshDraw.inc, included by Geom/SkinnedMesh.cpp) keeps retail's early outs
// and decisions and calls skinnedMeshHandOver for an instance retail would draw; this file hands the
// instance's state to the scene in the scene's terms: the template's scene mesh
// (Import/SkinnedMesh.h), the variant of its geom and lod, the joints of that lod (each palette
// entry's matrix times the engine's bone matrix times the transform), their world bounds, the base
// opacity, first person as the overlay layer, the sun factor and the roof as its visibility, and its
// object's cull. Built into the renderer image, where the template types live. Retail layer (README,
// Rules). Design: docs/rend-rewrite/ (M3.12).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/SkinnedMesh.h"
#include "../../BF2/Geom/SkinnedMeshTemplate.h"

#include "../GpuScene/GpuScene.h"
#include "../Import/SkinnedMesh.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dice {
namespace hfe {
namespace geom {

// Mesh/SkinnedMeshDraw.inc.
struct SkinnedMeshFrame
{
    bool firstPerson = false;
    bool ownView = false;
    float sunFactor = 1.0f;
    bool underRoof = false;
};

namespace {

// The sky's visibility under a roof, as for bundled meshes (Mesh/BundledMeshScene.cpp). [CHOSEN]
// by eye, until M6's ambient occlusion replaces it.
constexpr float kRoofSky = 0.35f;

// a then b, as affine transforms with row vectors (the fourth columns ignored, as retail's shader
// reads the palette and the world matrix as 4 by 3): x (a b) = (x a) b.
void affine(const float* a, const float* b, float* out)
{
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 3; ++c)
        {
            float v = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c];
            if (r == 3)
                v += b[12 + c];
            out[r * 4 + c] = v;
        }
    out[3] = out[7] = out[11] = 0.0f;
    out[15] = 1.0f;
}

// The world box around every joint that moves some vertex, each joint's box placed by its matrix;
// excluded joints are left out. Returns false when no joint is placed.
bool worldBounds(const std::vector<::rendvk::retail::SkinnedJoint>& joints, const float* matrices,
                 const std::vector<bool>& excluded, float lo[3], float hi[3])
{
    bool any = false;
    for (int i = 0; i < 3; ++i)
    {
        lo[i] = 1e30f;
        hi[i] = -1e30f;
    }
    for (size_t j = 0; j < joints.size(); ++j)
    {
        const float* const b = joints[j].bounds;
        const float* const m = &matrices[j * 16];
        if (b[0] > b[3] || excluded[j])
            continue;
        for (int c = 0; c < 3; ++c)
        {
            float centre = m[12 + c], reach = 0.0f;
            for (int i = 0; i < 3; ++i)
            {
                centre += 0.5f * (b[i] + b[3 + i]) * m[i * 4 + c];
                reach += 0.5f * (b[3 + i] - b[i]) * std::fabs(m[i * 4 + c]);
            }
            lo[c] = std::min(lo[c], centre - reach);
            hi[c] = std::max(hi[c], centre + reach);
        }
        any = true;
    }
    return any;
}

} // namespace

::rendvk::gpuscene::InstanceId skinnedMeshHandOver(SkinnedMesh* mesh, const SkinnedMeshFrame& frame, const ::rendvk::gpuscene::Cull& cull)
{
    namespace gs = ::rendvk::gpuscene;
    namespace retail = ::rendvk::retail;
    static bool lightsLogged = false;
    if (!lightsLogged)
    {
        lightsLogged = true;
        ::rendvk::scene::skip("SkinnedMesh point lights and dynamic shadows (per-object gather)", "M6");
    }

    retail::skinnedRefresh();
    SkinnedMeshTemplate* const t = mesh->m_template;
    const retail::SkinnedTemplate& imported = t->m_import;
    if (!gs::alive(imported.mesh))
        return gs::InstanceId();
    // Lod 0 with its generated levels unless the engine chose a lod (decision 10); the joints are
    // that lod's.
    const bool chosen = mesh->m_lodExplicit != 0;
    const unsigned int geomIndex = mesh->m_geomIndex;
    const unsigned int lodIndex = chosen ? mesh->m_lodIndex : 0u;
    const uint32_t variant = retail::skinnedVariant(*t, geomIndex, lodIndex, chosen);
    if (variant == ~0u || geomIndex >= imported.joints.size() || lodIndex >= imported.joints[geomIndex].size() ||
        geomIndex >= t->m_geoms.size() || lodIndex >= t->m_geoms[geomIndex].lods.size())
        return gs::InstanceId();
    const std::vector<retail::SkinnedJoint>& joints = imported.joints[geomIndex][lodIndex];
    const SkinnedMeshLod& lod = t->m_geoms[geomIndex].lods[lodIndex];
    const float* const transform = mesh->getGeometryTransformation()->m;

    // Each joint as retail's palette entry places it (updateBonePalettes): the part's own matrix times
    // the engine's bone, the identity without a skeleton, zero for the excluded part; then into the
    // world by the transform.
    retail::SkinnedInstance& instance = mesh->m_scene;
    const uint32_t count = static_cast<uint32_t>(joints.size());
    instance.matrices.resize(size_t(count) * 16);
    instance.joints.resize(count);
    std::vector<bool> excluded(count, false);
    static const float kZero[16] = {0.0f};
    for (uint32_t j = 0; j < count; ++j)
    {
        float* const out = &instance.matrices[size_t(j) * 16];
        instance.joints[j] = out;
        const SkinnedMeshPart& part = lod.parts[joints[j].palette][joints[j].entry];
        if (!mesh->m_boneTransforms || part.partId < 0 ||
            static_cast<unsigned int>(part.partId) >= mesh->m_boneTransformCount)
        {
            // No skeleton (or a bone past the skeleton the engine handed in): the identity.
            std::memcpy(out, transform, 16 * sizeof(float));
            continue;
        }
        if (mesh->m_excludedPart == part.partId)
        {
            affine(kZero, transform, out);
            excluded[j] = true;
            continue;
        }
        float palette[16];
        affine(part.transform.m, mesh->m_boneTransforms[part.partId].m, palette);
        affine(palette, transform, out);
    }

    const float opacity = mesh->m_float28;  // the base opacity; the fade is the scene's
    gs::Visibility visibility;
    visibility.sun = frame.sunFactor;
    visibility.sky = frame.underRoof ? kRoofSky : 1.0f;
    const gs::Layer layer = !frame.firstPerson ? gs::Layer::world
                            : frame.ownView    ? gs::Layer::overlayView
                                               : gs::Layer::overlay;
    if (!gs::alive(instance.id))
    {
        gs::InstanceDesc desc;
        desc.mesh = imported.mesh;
        desc.variant = variant;
        desc.transform = transform;
        desc.opacity = opacity;
        desc.layer = layer;
        desc.visibility = visibility;
        desc.cull = cull;
        instance.id = gs::addInstance(desc);
        if (!gs::alive(instance.id))
            return gs::InstanceId();
    }
    else
    {
        gs::setTransform(instance.id, transform);
        gs::setVariant(instance.id, variant);
        gs::setOpacity(instance.id, opacity);
        gs::setLayer(instance.id, layer);
        gs::setVisibility(instance.id, visibility);
        gs::setCull(instance.id, cull);
        gs::setHidden(instance.id, false);
    }
    gs::setJoints(instance.id, instance.joints.data(), count);
    float lo[3], hi[3];
    if (worldBounds(joints, instance.matrices.data(), excluded, lo, hi))
        gs::setWorldBounds(instance.id, lo, hi);
    else
        gs::setWorldBounds(instance.id, nullptr, nullptr);
    return instance.id;
}

} // namespace geom
} // namespace hfe
} // namespace dice
