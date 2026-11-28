// rend-rewrite M3.5: the retail import of static meshes, part of the retail layer (README, Rules).
//
// When a static mesh template loads, each of its retail materials (every geom, lod and material)
// becomes a part: its triangles as a triangle-list range of the template's pool geometry
// (Mesh/Mesh.h; strips are rewritten as lists), and a native material instance translated from the
// material's technique and textures. Materials without dirt or crack become standard-surface
// instances (Material/Standard.h); those with dirt or crack become instances of the retail static
// layers (Import/StaticLayersBlock.h), a model this layer registers and owns. This is the only code
// that knows the static-mesh technique bits.
//
// Since M3.6 each template becomes a mesh of the GPU scene (GpuScene/GpuScene.h) once its materials
// are imported: its parts in the order of the template's material tree, and a variant for every
// geom and lod (staticVariant). The per-frame touch (Mesh/StaticMeshScene.cpp) registers each
// StaticMesh as an instance of that mesh the first time it is drawn.
//
// The parts live in the template (StaticMeshTemplate::m_import) and are destroyed with it, before
// its textures are released; the scene mesh, and with it every instance of it, goes first. A material's textures usually get their images after the template has
// loaded (the texture manager loads them later, and replaces them in place on a reload), so every
// imported instance is rebuilt before the next draw whenever a texture gets an image
// (texture::images, refresh).
// Design: docs/rend-rewrite/ (M3.5).
#ifndef RENDVK_IMPORT_STATIC_MESH_H
#define RENDVK_IMPORT_STATIC_MESH_H

#include "../GpuScene/GpuScene.h"
#include "../Material/Material.h"

#include <cstdint>
#include <vector>

namespace dice {
namespace hfe {
namespace geom {
class StaticMeshTemplate;
class StaticMeshMaterial;
} // namespace geom
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

// One retail material of a template, imported.
struct StaticPart
{
    const ::dice::hfe::geom::StaticMeshMaterial* material = nullptr;
    // A triangle list in the template's pool indices: `indexCount` indices from `firstIndex`, each
    // added to `vertexOffset`.
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    material::Instance instance;  // null until the materials are imported, or if none could be made
    uint32_t scenePart = ~0u;      // the part's index in the scene mesh
};

// A static mesh template's import: its parts, sorted by material, and its scene mesh.
struct StaticTemplate
{
    std::vector<StaticPart> parts;
    gpuscene::MeshId mesh;
    std::vector<uint32_t> firstVariant;  // per geom: the variant of its lod 0
};

// A StaticMesh's place in the GPU scene (StaticMesh::m_scene): null until it is first drawn.
struct StaticInstance
{
    gpuscene::InstanceId id;
};

// From the Vulkan StaticMeshTemplate::buildIndexBuffer, with the template's `count` file indices:
// records every material's range as a part. For a template of triangle strips `lists` receives the
// whole index buffer rewritten as triangle lists (degenerate triangles dropped), to be uploaded in
// place of the file's; for triangle lists it is left empty.
void staticIndices(::dice::hfe::geom::StaticMeshTemplate& t, const uint16_t* indices, uint32_t count,
                   std::vector<uint16_t>& lists);

// From the end of the Vulkan StaticMeshTemplate::finalizeMaterials, once the materials' textures
// are bound: translates every part's material into a material instance and registers the template
// as a scene mesh (replacing one registered before).
void staticMaterials(::dice::hfe::geom::StaticMeshTemplate& t);

// The scene variant of geom `geom`, lod `lod` of `t`; ~0u if the template has no such lod.
uint32_t staticVariant(const ::dice::hfe::geom::StaticMeshTemplate& t, unsigned int geom, unsigned int lod);

// Removes the StaticMesh's scene instance. Called from ~StaticMesh.
void staticInstanceRelease(StaticInstance& instance);

// Removes the template's scene mesh, destroys its material instances and forgets its parts. Called when the template releases its
// shaders and streams, before the textures go.
void staticRelease(::dice::hfe::geom::StaticMeshTemplate& t);

// Rebuilds every imported instance's block if a texture got an image since the last call.
// Called before the frame's draws are added.
void refresh();

} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_STATIC_MESH_H
