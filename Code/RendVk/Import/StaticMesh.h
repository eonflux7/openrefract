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
// Since M3.8 retail's distance lods are not drawn (decision 10). Each geom's lod 0 gets a chain of
// generated levels when its indices load (Lod/Lod.h), appended to the template's index range, and a
// variant of its own that carries them: an instance whose lod the engine did not choose draws that
// variant, and the scene picks its level. A lod the engine chooses (StaticMesh::setLod) is drawn as
// authored, without levels.
//
// The parts live in the template (StaticMeshTemplate::m_import) and are destroyed with it, before
// its textures are released; the scene mesh, and with it every instance of it, goes first. A material's textures usually get their images after the template has
// loaded (the texture manager loads them later, and replaces them in place on a reload), so every
// imported instance is rebuilt before the next draw whenever a texture gets an image
// (texture::images, refresh).
//
// Since M5.5 vegetation templates (StaticMeshTemplate::m_isVegetation: the trees, whose paths hold
// "vegitation") import their leaf materials (retail's non-tiled ones, which its leaf shader draws)
// as foliage surfaces (Material/Foliage.h) and carry wind weights (staticWind); every variant's
// bounds are grown by how far the wind can move a vertex.
//
// Since M5.11 water templates (StaticMeshTemplate::m_isWater: paths under objects/water/) import every
// material as a water surface (Import/Water.h), with the cascade weights of the body's size.
//
// Since M5.7 road templates (StaticMeshTemplate::m_isRoad: paths under objects/roads/) are blended by
// their base colour's alpha (opaque for the "noBlend" ones), as retail's road shaders. A flat one (lod
// 0 at most 10 cm tall: the intersections) is not a scene instance: its first geom's lod 0 becomes a
// mesh of the ground overlay (Overlay/Overlay.h), and each placed StaticMesh of it a writer
// (staticRoadSync), drawn after the compiled roads. A solid one (the concrete slabs for airstrips and
// pads, which have collision) is a scene instance as any static mesh.
// Design: docs/subsystems/renderer/ (M3.5, M5.5, M5.7).
#ifndef RENDVK_IMPORT_STATIC_MESH_H
#define RENDVK_IMPORT_STATIC_MESH_H

#include "../GpuScene/GpuScene.h"
#include "../Impostor/Impostor.h"
#include "../Material/Material.h"
#include "../Overlay/Overlay.h"
#include "../Water/Water.h"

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

    // A lod-0 part's generated levels (M3.8), coarser ones later: each a range of the template's
    // pool indices with the part's vertex offset, and its part in the scene mesh. Since M5.12 a leaf
    // part's levels are its thinned cards (Lod/Lod.h, thinCards): ranges of the template's card
    // geometry (StaticTemplate::cards, the scene mesh's geometry 1) with offsets of their own.
    struct Level
    {
        uint32_t firstIndex = 0;
        uint32_t indexCount = 0;
        uint32_t scenePart = ~0u;
        int32_t vertexOffset = 0;
        bool cards = false;
    };
    std::vector<Level> levels;
};

// A static mesh template's import: its parts, sorted by material, and its scene mesh.
struct StaticTemplate
{
    std::vector<StaticPart> parts;
    gpuscene::MeshId mesh;
    std::vector<uint32_t> firstVariant;      // per geom: the variant of its lod 0
    std::vector<uint32_t> generatedVariant;  // per geom: the variant of its lod 0 with its levels
    std::vector<std::vector<float>> levelErrors;  // per geom: its generated levels' errors

    // The file's vertex positions, three floats each, from buildVertexBuffers (which frees the
    // file's data) to buildIndexBuffer, which simplifies with them and frees them.
    std::vector<float> positions;
    // M5.12, vegetation only: the vertex range as uploaded, kept likewise for the thinned cards'
    // copies; the cards' geometry, its bounds in the mesh's units; and the template's impostor, the
    // last level of its geom 0.
    std::vector<char> vertexBytes;
    mesh::Geometry cards;
    float cardsMin[3] = {0.0f, 0.0f, 0.0f};
    float cardsMax[3] = {0.0f, 0.0f, 0.0f};
    impostor::Id impostor;
    // How far the wind can move a vertex at strength 1, in metres (M5.5): the variants' bounds grow
    // by it. 0 without wind weights.
    float windReach = 0.0f;
    // M5.7: a road template's overlay mesh (its geom 0, lod 0); null for other templates.
    overlay::MeshId roadMesh;
    // M5.11: a water template's size, the square root of its geom 0, lod 0's area seen from above
    // (metres), for its surfaces' cascade weights (Import/Water.h); 0 for other templates.
    float waterSize = 0.0f;
};

// A StaticMesh's place in the GPU scene (StaticMesh::m_scene): null until it is first drawn.
struct StaticInstance
{
    gpuscene::InstanceId id;
    // M5.7: a road's writer in the ground overlay, and the transform it was placed with.
    overlay::WriterId road;
    float roadPlaced[12] = {};
    // M5.11: a water static's published height (water::addBody).
    water::BodyId waterBody;
};

// From the Vulkan StaticMeshTemplate::buildIndexBuffer, with the template's `count` file indices:
// records every material's range as a part, and generates each geom's levels from its lod 0 with
// the template's positions (which it frees). `lists` receives the index buffer to upload in place
// of the file's: the file's triangle lists, or its triangle strips rewritten as lists (degenerate
// triangles dropped), followed by the generated levels. It is left empty when the file's indices
// can be uploaded as they are.
void staticIndices(::dice::hfe::geom::StaticMeshTemplate& t, const uint16_t* indices, uint32_t count,
                   std::vector<uint16_t>& lists);

// From the Vulkan StaticMeshTemplate::buildVertexBuffers of a vegetation template, once retail's
// vegetation pass has marked the leaf materials: writes each vertex's foliage attribute (Mesh/Mesh.h,
// Usage::foliage) as four halves to `out`, one vertex after another, from the file's positions,
// and sets the template's windReach. The whole plant bends about its origin by its height alone
// (retail sways leaves by (R + y)^2 / 1024; trunks too here, so leaves stay on their branches);
// leaves flutter as well. Retail has no per-vertex occlusion for trees: it is 1.
void staticWind(::dice::hfe::geom::StaticMeshTemplate& t, void* out);

// From the end of the Vulkan StaticMeshTemplate::finalizeMaterials, once the materials' textures
// are bound: translates every part's material into a material instance and registers the template
// as a scene mesh (replacing one registered before).
void staticMaterials(::dice::hfe::geom::StaticMeshTemplate& t);

// The scene variant of geom `geom`, lod `lod` of `t`: the authored lod when the engine chose it
// (`chosen`), else lod 0 with its generated levels if it has any. ~0u if the template has no such
// lod.
uint32_t staticVariant(const ::dice::hfe::geom::StaticMeshTemplate& t, unsigned int geom, unsigned int lod,
                       bool chosen);

// M5.7: places a road template's StaticMesh in the ground overlay with its world transform (a
// row-vector 4 by 4 matrix), or moves it there when the transform changed. Called by the scene's sync
// in place of a scene instance.
void staticRoadSync(const ::dice::hfe::geom::StaticMeshTemplate& t, StaticInstance& instance, const float* transform);

// M5.11: publishes a water static's height, its transform's (water templates are flat at their
// origin), as its instance's water body. Called by the scene's sync with the instance it handed
// over.
void staticWaterBody(StaticInstance& instance, const float* transform);

// Removes the StaticMesh's scene instance (and its road writer and water body). Called from
// ~StaticMesh.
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
