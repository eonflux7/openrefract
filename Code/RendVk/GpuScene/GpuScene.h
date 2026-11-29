// rend-rewrite M3.6, M3.9: the GPU scene.
//
// The world's meshes and their instances, kept in GPU buffers for as long as the content lives:
// - a mesh is a geometry in the geometry pool (Mesh/Mesh.h), its parts (a triangle-list range and a
//   material instance each, Material/Material.h) and its variants (the parts drawn together, and
//   their bounds; an alternative form of the mesh), each with an optional chain of coarser levels
//   of detail (Lod/Lod.h) that the scene picks from by the instance's projected size;
// - an instance is a mesh placed in the world: the variant it draws, its world transform and the
//   one before it, its opacity and its baked inputs.
// Both are registered once and changed only when something about them changes; setters compare
// with what the scene holds, so a caller can hand over its current values every frame and only real
// changes travel to the GPU. Each frame the instances to draw are touched (the frame's live list);
// before the scene pass opens, a compute pass (Shaders/cull.slang) culls the live list against the
// view, picks each instance's level and writes the opaque draws, and the world half draws the
// opaque bucket with indirect draws and the transparent one from the CPU in their places in the
// scene pass (Scene/Scene.h). Every shading model's scene entry reads the records through
// Shaders/meshscene.slang, the draw's index arriving as its first instance.
//
// No D3D or engine type appears here, and nothing here knows retail content (README, Rules): the
// retail layer registers, changes and touches what it imports. Design: docs/rend-rewrite/ (M3.6).
#ifndef RENDVK_GPUSCENE_GPUSCENE_H
#define RENDVK_GPUSCENE_GPUSCENE_H

#include "../Gfx/Device.h"
#include "../Material/Material.h"
#include "../Mesh/Mesh.h"

#include <cstdint>

namespace rendvk {
namespace gpuscene {

// Handles. A removed mesh or instance leaves its handle stale; calls on a stale or null handle do
// nothing.
struct MeshId
{
    uint32_t index = 0;
    uint32_t generation = 0;  // 0 only for the null handle
    explicit operator bool() const { return generation != 0; }
};

struct InstanceId
{
    uint32_t index = 0;
    uint32_t generation = 0;
    explicit operator bool() const { return generation != 0; }
};

// One part of a mesh: `indexCount` indices of the mesh's geometry from `firstIndex` on, each added
// to `vertexOffset`, drawn as a triangle list with `material`.
struct Part
{
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    material::Instance material;
};

// A coarser form of a variant: `partCount` parts from `firstPart`, drawn in place of the variant's
// own parts while `error` (the largest distance of its surface from theirs, in the mesh's units)
// projects to less than a pixel at the instance's distance.
struct Level
{
    uint32_t firstPart = 0;
    uint32_t partCount = 0;
    float error = 0.0f;
};

// The parts an instance of a mesh draws together: `partCount` parts from `firstPart`, and their
// bounding box in the mesh's own space; and its coarser levels, `levelCount` of the mesh's levels
// from `firstLevel`, finest first with growing errors. Each frame the scene draws the coarsest level
// that projects below a pixel, or the variant's own parts if none does. A variant without levels is
// always drawn as it is.
struct Variant
{
    uint32_t firstPart = 0;
    uint32_t partCount = 0;
    float boundsMin[3] = {0.0f, 0.0f, 0.0f};
    float boundsMax[3] = {0.0f, 0.0f, 0.0f};
    uint32_t firstLevel = 0;
    uint32_t levelCount = 0;
};

struct MeshDesc
{
    const mesh::Geometry* geometry = nullptr;  // in the pool; must outlive the mesh
    const Part* parts = nullptr;
    uint32_t partCount = 0;
    const Variant* variants = nullptr;
    uint32_t variantCount = 0;
    const Level* levels = nullptr;
    uint32_t levelCount = 0;
    const char* name = nullptr;  // for logs; copied
};

// Registers a mesh; its records reach the GPU before the next draw. Returns the null handle, after
// logging why, for a mesh without geometry, parts or variants, or a variant or level outside its
// parts or levels.
MeshId addMesh(const MeshDesc& desc);

// Removes a mesh and every instance of it.
void removeMesh(MeshId mesh);

// Replaces the material of one part (a material instance that was rebuilt).
void setMaterial(MeshId mesh, uint32_t part, material::Instance instance);

// A texture channel: red, green, blue, alpha; kNoChannel for none.
constexpr uint8_t kNoChannel = 0xFF;

// An instance's baked inputs: lighting computed ahead of time into a texture over the instance's
// surface, read with texture coordinate set `texcoordSet` placed by `uvTransform` (uv * xy + zw,
// after the geometry's texture coordinate scale). Each input reads one channel:
// - occlusion: ambient occlusion, multiplying the material's (1 open, 0 occluded);
// - shadow: the sun's visibility, scaling the sun (1 lit, 0 in shadow);
// - light: baked diffuse light, adding `light` (illuminance in lux, linear RGB) times the channel.
// An absent texture, or a geometry without that set, gives no baked input.
struct Baked
{
    gfx::Texture texture;
    uint8_t texcoordSet = 0;
    float uvTransform[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    uint8_t occlusionChannel = kNoChannel;
    uint8_t shadowChannel = kNoChannel;
    uint8_t lightChannel = kNoChannel;
    float light[3] = {0.0f, 0.0f, 0.0f};
};

struct InstanceDesc
{
    MeshId mesh;
    uint32_t variant = 0;
    const float* transform = nullptr;  // 16 floats, row vectors, affine; copied
    float opacity = 1.0f;              // multiplies alpha; below 1 the instance draws blended
    Baked baked;
};

// Registers an instance of a live mesh. Its previous transform starts as its transform. Returns the
// null handle for a stale mesh, a variant the mesh does not have or no transform.
InstanceId addInstance(const InstanceDesc& desc);

void removeInstance(InstanceId instance);
bool alive(InstanceId instance);
bool alive(MeshId mesh);

// Changes, each compared with what the scene holds. A transform set in a frame makes the transform
// held until then the previous one; an instance whose transform was not set in a frame has a
// previous transform equal to its transform in that frame. A variant the mesh does not have is
// ignored.
void setTransform(InstanceId instance, const float* transform);
void setVariant(InstanceId instance, uint32_t variant);
void setOpacity(InstanceId instance, float opacity);
void setBaked(InstanceId instance, const Baked& baked);

// Draws the instance in the frame being built. Every instance drawn needs a touch each frame;
// touching twice in a frame draws it once.
void touch(InstanceId instance);

// Opaque parts are culled and drawn on the GPU: one indirect draw for each pipeline and index buffer
// in use, its draws in the order the culling pass wrote them. Transparent ones (an instance whose
// opacity is below 1, or a blended material) are culled on the CPU and drawn back to front by their
// instance's position, with the blended form of their pipeline, so they blend over what is drawn and
// test depth without writing it.
enum class Bucket : uint8_t
{
    opaque,
    transparent,
};

// Starts the frame's live list empty.
void beginFrame();

// Prepares the frame's draws from the instances touched so far, outside a pass on `cmd`, with the
// camera scene::begin set (it calls this before it opens the scene pass): uploads the changes,
// builds the transparent bucket and runs the culling pass over the opaque instances. Touches after
// it are drawn the next frame; later calls in the frame do nothing.
void cull(gfx::CommandList& cmd);

// Draws the bucket into the scene pass open on `cmd`, with its frame constants. Draws nothing in a
// frame that cull() has not prepared.
void draw(gfx::CommandList& cmd, Bucket bucket);

// Ends the frame: hands its counters to the device's timing (Device::addCount: "gpuscene <name>").
void endFrame();

// Logs the numbers of meshes and instances, with `when`. The scene also logs "empty" when its last
// instance is removed.
void logCounts(const char* when);

// Makes the culling pass's pipeline and gives the standard surface (Material/Standard.h) its
// scene-pass entry, Shaders/standardscene.slang. Called with the scene's (scene::prepare), after the
// material system is prepared.
void prepare();

// Drops the GPU buffers; the scene's CPU copies stay, and the next draw uploads them again. Called
// when the device goes (scene::release).
void release();

// The counts of the last frame drawn. The culling pass's counts (visible to droppedDraws) cover
// the opaque draws and are read back from the GPU without waiting, so they are those of a frame up
// to three frames earlier.
struct Stats
{
    uint32_t meshes = 0;
    uint32_t instances = 0;
    uint32_t live = 0;               // instances touched
    uint32_t changedTransforms = 0;  // transforms set to a different value
    uint32_t visible = 0;            // opaque instances in the view
    uint32_t draws = 0;              // opaque draws
    uint32_t levelDraws = 0;         // of them, draws of a coarser level's parts
    uint64_t triangles = 0;          // in the opaque draws
    uint32_t droppedDraws = 0;       // past their bin's capacity; 0 unless the capacities are wrong
    uint32_t transparentDraws = 0;
    uint32_t bins = 0;               // indirect draws
    uint64_t uploadedBytes = 0;      // records uploaded
};
Stats stats();

} // namespace gpuscene
} // namespace rendvk

#endif // RENDVK_GPUSCENE_GPUSCENE_H
