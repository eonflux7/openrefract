// rend-rewrite M3.12: the retail import of skinned meshes, part of the retail layer (README, Rules).
//
// A skinned mesh (soldiers, their first-person arms, kits, flags, parachutes) bends with a skeleton
// the engine animates: each vertex follows two of its lod's palette entries, blended by one weight,
// and each palette entry places a bone part by a matrix of its own times the engine's bone matrix.
// Retail keeps one palette per material of a lod. The import turns a skinned template into a jointed
// GPU scene mesh (GpuScene/GpuScene.h) whose vertices carry two joints and two weights: per lod the
// palettes are laid end to end as one joint list, and each vertex's bone indices are remapped into
// that list by the material its vertex range belongs to. Each retail material (every geom, lod and
// material) becomes a part with a standard-surface instance (Material/Standard.h); every geom and lod
// a variant, with the geom's lod 0 given generated levels of detail (Lod/Lod.h, decision 10). The
// import also records each joint's bounds in the vertices' own space, from which the touch builds an
// instance's world bounds.
//
// Object-space normal maps (`_b_os`, most of the soldiers') are converted to tangent space over the
// mesh (Import/ObjectNormals.h); tangent-space ones (`_b`) are used as they are.
//
// The per-frame touch (Mesh/SkinnedMeshScene.cpp) registers each SkinnedMesh as an instance the
// first time it is drawn and hands over the joint matrices of the lod it draws. This is the only code
// that knows the skinned-mesh technique names, texture slots and palettes.
//
// The import lives in the template (SkinnedMeshTemplate::m_import) and is released before the
// template's materials (and with them its textures) go. Textures get their images after the template
// has loaded, so the instances are rebuilt whenever a texture gets one (skinnedRefresh).
// Design: docs/subsystems/renderer/ (M3.12).
#ifndef RENDVK_IMPORT_SKINNED_MESH_H
#define RENDVK_IMPORT_SKINNED_MESH_H

#include "../GpuScene/GpuScene.h"
#include "../Material/Material.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace dice {
namespace hfe {
namespace dx9rend {
struct EngineTexture;
} // namespace dx9rend
namespace geom {
class SkinnedMeshTemplate;
class SkinnedMesh;
struct SkinnedMeshMaterial;
} // namespace geom
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

// One retail material of a skinned template, imported.
struct SkinnedPart
{
    const ::dice::hfe::geom::SkinnedMeshMaterial* material = nullptr;
    uint32_t geom = 0, lod = 0, index = 0;  // its place in the material tree
    uint32_t firstIndex = 0;  // a triangle list in the template's pool indices
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    material::Instance instance;  // null until the materials are imported
    uint32_t scenePart = ~0u;

    // Read from the texture names once, when the part is recorded.
    const ::dice::hfe::dx9rend::EngineTexture* normalMap = nullptr;
    bool objectSpaceNormal = false;  // the normal map is an object-space one (`_b_os`)
    std::string normalMapPath;       // for logs
    float roughness = 0.7f;          // the surface class's
    float specularOcclusion = 0.5f;  // likewise

    struct Level
    {
        uint32_t firstIndex = 0;
        uint32_t indexCount = 0;
        uint32_t scenePart = ~0u;
    };
    std::vector<Level> levels;
};

// One joint of a lod's list: palette entry `entry` of palette `palette` (the lod's part vector of
// that material), and the box, in the vertices' own space, around every vertex that it moves with a
// weight above 0 (min above max when there is none).
struct SkinnedJoint
{
    uint8_t palette = 0;
    uint8_t entry = 0;
    float bounds[6] = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
};

// A skinned template's import.
struct SkinnedTemplate
{
    std::vector<SkinnedPart> parts;  // in the order of the material tree (geom, lod, material)
    gpuscene::MeshId mesh;
    std::vector<uint32_t> firstVariant;      // per geom: the variant of its lod 0
    std::vector<uint32_t> generatedVariant;  // per geom: the variant of its lod 0 with its levels
    std::vector<std::vector<float>> levelErrors;

    // Per geom and lod, the joint list the lod's vertices are remapped into.
    std::vector<std::vector<std::vector<SkinnedJoint>>> joints;

    // The technique name of each material (lowercased, as readMaterials reads it), by
    // techniqueKey(geom, lod, material).
    std::map<uint32_t, std::string> techniques;

    // The file's vertices in the bind pose, for the levels of detail (positions, freed once they are
    // made) and the normal-map conversion (normals, tangents with the bitangent's sign, texture
    // coordinates; kept while the template lives, so a reloaded map is converted again), and the
    // file's indices for the conversion.
    std::vector<float> positions;
    std::vector<float> normals;
    std::vector<float> tangents;
    std::vector<float> texcoords;
    std::vector<uint16_t> indices;
};

inline uint32_t techniqueKey(uint32_t geom, uint32_t lod, uint32_t material)
{
    return (geom << 16) | (lod << 8) | material;
}

// A SkinnedMesh's place in the GPU scene (SkinnedMesh::m_scene): null until it is first drawn.
struct SkinnedInstance
{
    gpuscene::InstanceId id;
    std::vector<float> matrices;       // the frame's joint matrices, 16 floats each, reused
    std::vector<const float*> joints;  // pointers into them
};

// From SkinnedMeshTemplate::readMaterials: the technique name of material `material` of lod `lod`
// of geom `geom` (the destination lod, after skipped lods).
void skinnedTechnique(::dice::hfe::geom::SkinnedMeshTemplate& t, uint32_t geom, uint32_t lod, uint32_t material,
                      const char* name);

// Where the file's vertex (m_vertexStride bytes) holds each element, from its vertex declaration;
// -1 for an element it does not have. Positions, normals and tangents are float3, the blend weight
// float1, texture coordinates float2, and the blend indices four bytes: two palette indices, the
// bitangent's flip and one unused.
struct SkinnedFileLayout
{
    int position = -1;
    int normal = -1;
    int blendWeight = -1;
    int blendIndices = -1;
    int texcoord0 = -1;
    int tangent = -1;
};

// From the Vulkan SkinnedMeshTemplate::buildVertexBuffers (after readLods and readMaterials):
// converts the file's vertices (m_vertexData, laid out as `layout` says) into the pool geometry,
// remapping each vertex's palette indices into its lod's joint list, and records the joints' bounds.
// Logs and leaves the geometry empty for a layout without a position, normal, blend weight, blend
// indices or first texture coordinates.
void skinnedVertices(::dice::hfe::geom::SkinnedMeshTemplate& t, const SkinnedFileLayout& layout);

// From the Vulkan SkinnedMeshTemplate::buildIndexBuffer: records every material's range as a part,
// generates each geom's levels from its lod 0 and uploads the indices with the levels appended.
void skinnedIndices(::dice::hfe::geom::SkinnedMeshTemplate& t, const uint16_t* indices, uint32_t count);

// From the Vulkan SkinnedMeshTemplate::finalizeMaterials: translates every part's material into a
// material instance and registers the template as a scene mesh.
void skinnedMaterials(::dice::hfe::geom::SkinnedMeshTemplate& t);

// The scene variant of geom `geom`, lod `lod`, as bundledVariant chooses it; ~0u if there is none.
uint32_t skinnedVariant(const ::dice::hfe::geom::SkinnedMeshTemplate& t, unsigned int geom, unsigned int lod,
                        bool chosen);

// Removes the SkinnedMesh's scene instance. Called from ~SkinnedMesh.
void skinnedInstanceRelease(SkinnedInstance& instance);

// Removes the template's scene mesh, destroys its material instances and normal-map conversions,
// gives its geometry back and forgets its parts. Called when the template is destroyed, before its
// materials release their textures.
void skinnedRelease(::dice::hfe::geom::SkinnedMeshTemplate& t);

// Rebuilds every imported skinned instance's block if a texture got an image, or a normal-map
// conversion finished (ObjectNormals.h, poll), since the last call.
void skinnedRefresh();

} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_SKINNED_MESH_H
