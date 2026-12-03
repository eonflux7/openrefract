// rend-rewrite M3.11, M5.2: bundled meshes in the GPU scene (GpuScene/GpuScene.h). The bundled mesh's
// sync (Mesh/BundledMeshDraw.inc, included by Geom/BundledMeshDraw.cpp) keeps retail's early outs
// and decisions and calls bundledMeshHandOver for an instance retail would draw; this file hands the
// instance's state to the scene in the scene's terms: the template's scene mesh
// (Import/BundledMesh.h), the variant of its geom and lod, its part matrices as joints (part 0's as
// its transform), their world bounds, the base opacity, the UV matrices as texture transforms,
// first person as the overlay layer, the sun factor and the roof as its visibility, and its
// object's cull.
// Built into the renderer image, where the template types live. Retail layer (README, Rules).
// Design: docs/subsystems/renderer/ (M3.11).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/BundledMesh.h"
#include "../../BF2/Geom/BundledMeshTemplate.h"

#include "../GpuScene/GpuScene.h"
#include "../Import/BundledMesh.h"
#include "../Import/StaticMesh.h"
#include "../Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dice {
namespace hfe {
namespace geom {

// Mesh/BundledMeshDraw.inc.
struct BundledMeshFrame
{
    bool firstPerson = false;
    bool ownView = false;
    float sunFactor = 1.0f;
    bool underRoof = false;
};

namespace {

// The sky's visibility under a roof (the height probe's upward ray hit something): the ambient a
// covered vehicle keeps. [CHOSEN] by eye, until M6's ambient occlusion replaces it.
constexpr float kRoofSky = 0.35f;

// The share of a glow's half side over which its visibility is measured, and by which its test is
// pulled towards the camera: about a light fixture's size (0.1 m for glow3). A larger disc pulled
// further carries a ceiling light's test through a thin wall, and the light leaks. [CHOSEN]
constexpr float kGlowTestShare = 0.05f;

const Mat4& zeroMatrix()
{
    return bundledMeshZeroMatrix();
}

// The texture transform of a UV matrix (BundledMesh::setUvTranslation and setUvRotation): retail's
// shader takes the second texture coordinates through its upper three rows as
// uv = c.x * row 0 + c.y * row 1 + row 2 (RaShaderBM.fx, calcUVRotation).
void textureTransform(const Mat4& m, float out[6])
{
    out[0] = m.m[0];
    out[1] = m.m[4];
    out[2] = m.m[8];
    out[3] = m.m[1];
    out[4] = m.m[5];
    out[5] = m.m[9];
}

// The world box around every part some vertex names, each part's own box placed by its matrix;
// hidden parts (a zero matrix) are left out. Returns false when no part is placed.
bool worldBounds(const ::rendvk::retail::BundledTemplate& t, const float* const* joints, uint32_t count, float lo[3], float hi[3])
{
    bool any = false;
    for (int i = 0; i < 3; ++i)
    {
        lo[i] = 1e30f;
        hi[i] = -1e30f;
    }
    const uint32_t parts = std::min<uint32_t>(count, static_cast<uint32_t>(t.partBounds.size() / 6));
    for (uint32_t p = 0; p < parts; ++p)
    {
        const float* const b = &t.partBounds[size_t(p) * 6];
        const float* const m = joints[p];
        if (b[0] > b[3] || m[15] == 0.0f)
            continue;
        // Row vectors: world j = sum_i local i * m[i * 4 + j] + m[12 + j].
        for (int j = 0; j < 3; ++j)
        {
            float centre = m[12 + j], reach = 0.0f;
            for (int i = 0; i < 3; ++i)
            {
                const float c = 0.5f * (b[i] + b[3 + i]);
                const float e = 0.5f * (b[3 + i] - b[i]);
                centre += c * m[i * 4 + j];
                reach += e * std::fabs(m[i * 4 + j]);
            }
            lo[j] = std::min(lo[j], centre - reach);
            hi[j] = std::max(hi[j], centre + reach);
        }
        any = true;
    }
    return any;
}

// The template's glows of geom `geom` as glare sprites owned by the instance (M6.9), at part 0's place:
// retail's BMadditive turns each glow's square to face the camera about part 0's origin and draws
// it, without a depth test, at full brightness while a ray from the camera reaches the mesh, fading
// out once one does not. The sprite faces the camera, measures its visibility on the GPU and draws
// while the instance is shown (Glare/Glare.h).
void handOverGlows(const BundledMeshTemplate& t, unsigned int geom, ::rendvk::retail::BundledInstance& instance)
{
    namespace glare = ::rendvk::glare;
    namespace retail = ::rendvk::retail;
    const retail::BundledTemplate& imported = t.m_import;
    if (instance.glowGeom != geom)
    {
        for (glare::SpriteId sprite : instance.glows)
            glare::remove(sprite);
        instance.glows.clear();
        instance.glowGeom = geom;
    }
    if (imported.glows.empty())
        return;
    const float* const root = instance.joints[0];
    size_t next = 0;
    for (const retail::BundledGlow& glow : imported.glows)
    {
        if (glow.geom != geom)
            continue;
        glare::Desc d;
        // The square's centre placed by part 0's matrix (row vectors).
        for (int j = 0; j < 3; ++j)
            d.position[j] = glow.centre[0] * root[j] + glow.centre[1] * root[4 + j] + glow.centre[2] * root[8 + j] +
                            root[12 + j];
        d.halfSize = glow.halfSize;
        d.testRadius = glow.halfSize * kGlowTestShare;
        d.texture = retail::bundledGlowTexture(imported, glow);
        d.colour[0] = d.colour[1] = d.colour[2] = retail::bundledGlowLuminance();
        d.owner = instance.id;
        if (next < instance.glows.size())
            glare::set(instance.glows[next], d);
        else
            instance.glows.push_back(glare::add(d));
        ++next;
    }
}

} // namespace

::rendvk::gpuscene::InstanceId bundledMeshHandOver(BundledMesh* mesh, const BundledMeshFrame& frame, const ::rendvk::gpuscene::Cull& cull)
{
    namespace gs = ::rendvk::gpuscene;
    namespace retail = ::rendvk::retail;
    retail::bundledRefresh();
    BundledMeshTemplate* const t = mesh->m_template;
    const gs::MeshId sceneMesh = t->m_import.mesh;
    if (!gs::alive(sceneMesh))
        return gs::InstanceId();
    const uint32_t variant = retail::bundledVariant(*t, mesh->m_geomIndex, mesh->m_lodIndex, mesh->m_lodExplicit != 0);
    if (variant == ~0u)
        return gs::InstanceId();

    retail::BundledInstance& instance = mesh->m_scene;
    const uint32_t count = std::max<uint32_t>(t->m_maxPartCount, 1u);
    instance.joints.resize(count);
    for (uint32_t p = 0; p < count; ++p)
    {
        const Mat4* const m = mesh->m_partTransforms[p];
        instance.joints[p] = (m ? *m : zeroMatrix()).m;
    }
    const float* const transform = instance.joints[0];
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
        desc.mesh = sceneMesh;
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
    if (worldBounds(t->m_import, instance.joints.data(), count, lo, hi))
        gs::setWorldBounds(instance.id, lo, hi);
    else
        gs::setWorldBounds(instance.id, nullptr, nullptr);

    // The UV matrices of an animated mesh (m_dword10C + 1 of them), the identity until the engine
    // sets one.
    if (t->m_import.animatedTexcoords)
    {
        const uint32_t matrices = t->m_dword10C + 1;
        float transforms[6 * 16];
        const uint32_t n = std::min<uint32_t>(matrices, 16);
        for (uint32_t i = 0; i < n; ++i)
            textureTransform(mesh->m_uvMatrices ? mesh->m_uvMatrices[i] : Mat4::getIdentity(), &transforms[i * 6]);
        gs::setTextureTransforms(instance.id, transforms, n);
    }
    handOverGlows(*t, mesh->m_geomIndex, instance);
    return instance.id;
}

} // namespace geom
} // namespace hfe
} // namespace dice
