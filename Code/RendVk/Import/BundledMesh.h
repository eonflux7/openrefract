// rend-rewrite M3.11: the retail import of bundled meshes, part of the retail layer (README, Rules).
//
// A bundled mesh is a mesh of rigid parts (a vehicle's hull, turret, wheels and doors), each placed
// by a matrix the engine computes. Each vertex names its part. The import turns a bundled template
// into a jointed GPU scene mesh (GpuScene/GpuScene.h): its vertices into the geometry pool in the
// renderer's own layout (Mesh/Mesh.h), the part becoming the vertex's joint; each retail material
// (every geom, lod and material) into a part with a standard-surface instance (Material/Standard.h)
// translated from its technique name and textures; and every geom and lod into a variant, with the
// geom's lod 0 given generated levels of detail (Lod/Lod.h, decision 10). It also records each
// part's bounds in its own space, from which the touch builds an instance's world bounds.
//
// The per-frame touch (Mesh/BundledMeshScene.cpp) registers each BundledMesh as an instance of that
// mesh the first time it is drawn and hands over its part matrices as joints. This is the only code
// that knows the bundled-mesh technique names and texture slots.
//
// The import lives in the template (BundledMeshTemplate::m_import) and is released before the
// template's states (and with them its textures) go. Textures get their images after the template
// has loaded, so the instances are rebuilt whenever a texture gets one (bundledRefresh).
// Design: docs/subsystems/renderer/ (M3.11).
#ifndef RENDVK_IMPORT_BUNDLED_MESH_H
#define RENDVK_IMPORT_BUNDLED_MESH_H

#include "../GpuScene/GpuScene.h"
#include "../Material/Material.h"
#include "../Glare/Glare.h"

#include <cstdint>
#include <vector>

namespace dice {
namespace hfe {
namespace geom {
class BundledMeshTemplate;
class BundledMeshMaterial;
} // namespace geom
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

// One retail material of a bundled template, imported.
struct BundledPart
{
    const ::dice::hfe::geom::BundledMeshMaterial* material = nullptr;
    float staticGloss = 0.15f;  // the template's StaticGloss for the material (getSpecularStaticGloss)
    uint32_t firstIndex = 0;  // a triangle list in the template's pool indices
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    material::Instance instance;  // null until the materials are imported, or for a part not drawn
    uint32_t scenePart = ~0u;      // the part's index in the scene mesh

    // A lod-0 part's generated levels, as for static meshes.
    struct Level
    {
        uint32_t firstIndex = 0;
        uint32_t indexCount = 0;
        uint32_t scenePart = ~0u;
    };
    std::vector<Level> levels;

    // The box (min, max) around the vertices its indices reach, in their part's space; min above max
    // for none (M6.9: an additive glow's square).
    float bounds[6] = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
};

// An additive glow of a bundled template (M6.9): one `alpha_one` material (retail's BMadditive), which
// retail turns to face the camera about part 0's origin and fades by a ray to the camera. It becomes
// a glare sprite (Glare/Glare.h) of its square's size at part 0's place.
struct BundledGlow
{
    uint32_t geom = 0;
    uint32_t part = 0;           // in BundledTemplate::parts
    float centre[3] = {};        // its square's centre in part 0's space
    float halfSize = 0.0f;       // half its square's larger side, metres
};

// A bundled template's import.
struct BundledTemplate
{
    std::vector<BundledPart> parts;  // in the order of the material tree (geom, lod, material)
    gpuscene::MeshId mesh;
    std::vector<uint32_t> firstVariant;      // per geom: the variant of its lod 0
    std::vector<uint32_t> generatedVariant;  // per geom: the variant of its lod 0 with its levels
    std::vector<std::vector<float>> levelErrors;
    std::vector<BundledGlow> glows;  // the additive glows, from bundledMaterials

    // Each part's bounds in its own space (six floats: min, max), over every vertex that names it;
    // a part no vertex names has an empty box (min above max).
    std::vector<float> partBounds;
    bool animatedTexcoords = false;  // the geometry has the second set and texture transform index

    // The file's vertex positions (three floats each), from buildVertexBuffers (which frees the
    // file's data) to buildIndexBuffer, which simplifies with them and frees them.
    std::vector<float> positions;
};

// A BundledMesh's place in the GPU scene (BundledMesh::m_scene): null until it is first drawn.
struct BundledInstance
{
    gpuscene::InstanceId id;
    std::vector<const float*> joints;  // the frame's joint matrices, reused
    // The template's glows of geom `glowGeom` as glare sprites (M6.9), owned by the instance.
    std::vector<glare::SpriteId> glows;
    uint32_t glowGeom = ~0u;
};

// Where the file's vertex (m_vertexStride bytes) holds each element, from its vertex declaration;
// -1 for an element it does not have. Positions, normals and tangents are float3, texture
// coordinates float2, and the blend indices four bytes: the part, unused, the bitangent's flip and
// the texture transform index.
struct BundledFileLayout
{
    int position = -1;
    int normal = -1;
    int blendIndices = -1;
    int texcoord0 = -1;
    int texcoord1 = -1;
    int tangent = -1;
};

// From the Vulkan BundledMeshTemplate::buildVertexBuffers: converts the file's vertices
// (m_vertexData, laid out as `layout` says) into the pool geometry and the parts' bounds, and keeps
// the positions for bundledIndices. Logs and leaves the geometry empty for a layout without a
// position, normal, blend indices or first texture coordinates.
void bundledVertices(::dice::hfe::geom::BundledMeshTemplate& t, const BundledFileLayout& layout);

// From the Vulkan BundledMeshTemplate::buildIndexBuffer, with the template's file indices (the
// skipped lods already removed by readMaterials): records every material's range as a part,
// generates each geom's levels from its lod 0 and uploads the indices with the levels appended.
void bundledIndices(::dice::hfe::geom::BundledMeshTemplate& t, const uint16_t* indices, uint32_t count);

// From the Vulkan BundledMeshTemplate::finalizeMaterials: translates every part's material into a
// material instance and registers the template as a scene mesh.
void bundledMaterials(::dice::hfe::geom::BundledMeshTemplate& t);

// The scene variant of geom `geom`, lod `lod`: the authored lod when the engine chose it (`chosen`),
// else lod 0 with its generated levels if it has any. ~0u if the template has no such lod.
uint32_t bundledVariant(const ::dice::hfe::geom::BundledMeshTemplate& t, unsigned int geom, unsigned int lod,
                        bool chosen);

// The glow's texture (its material's colour map) as the device holds it now: its image may arrive
// after the template has loaded. The null handle for none.
gfx::Texture bundledGlowTexture(const BundledTemplate& imported, const BundledGlow& glow);

// The luminance of a glow per unit of its texture's linear colour: as bright as an unlit additive
// particle, a white texel as a white surface in retail's sun (scene::retailLux() / pi).
float bundledGlowLuminance();

// Removes the BundledMesh's scene instance and its glows. Called from ~BundledMesh.
void bundledInstanceRelease(BundledInstance& instance);

// Removes the template's scene mesh, destroys its material instances, gives its geometry back and
// forgets its parts. Called when the template is destroyed, before its states release their
// textures.
void bundledRelease(::dice::hfe::geom::BundledMeshTemplate& t);

// Rebuilds every imported bundled instance's block if a texture got an image since the last call.
void bundledRefresh();

} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_BUNDLED_MESH_H
