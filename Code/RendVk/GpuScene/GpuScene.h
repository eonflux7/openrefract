// rend-rewrite M3.6, M3.9, M5.2: the GPU scene.
//
// The world's meshes and their instances, kept in GPU buffers for as long as the content lives:
// - a mesh is a geometry in the geometry pool (Mesh/Mesh.h), its parts (a triangle-list range and a
//   material instance each, Material/Material.h) and its variants (the parts drawn together, and
//   their bounds; an alternative form of the mesh), each with an optional chain of coarser levels
//   of detail (Lod/Lod.h) that the scene picks from by the instance's projected size;
// - an instance is a mesh placed in the world: the variant it draws, its world transform and the
//   one before it, its opacity, its baked inputs and how it is culled by its size on screen; for a
//   jointed mesh its joints (since M3.11), for an animated texture its texture transforms, the
//   layer it draws in, and whether it is hidden.
// Both are registered once and changed only when something about them changes; setters compare
// with what the scene holds, so a caller can hand over its current values every frame and only real
// changes travel to the GPU. Since M5.2 an instance is drawn from the moment it is added until it is
// hidden or removed, with no work per frame on the CPU (GPU-resident, decision 10): before the scene
// pass opens, a compute pass (Shaders/cull.slang) runs over every instance, culls it against the
// view and by its size on screen, fades it, picks its level and writes the opaque draws into bins
// whose space is kept with the scene's changes, and the blended draws into one list that the GPU
// sorts back to front; the world half draws each bin with one indirect draw, and the blended list
// with one, in their places in the scene pass (Scene/Scene.h). Since M6.5 the culling pass also runs
// for depth views (DepthView below), whose draws write depth alone into targets of their own. Since
// M6.7 a bin whose model gives the unlit entries (Scene.h, kUnlitPass and kCutoutShadeUnlitPass) has
// an unlit twin, and the camera's culling sends the draws of an instance no listed local light
// reaches (scene::lightReach) there, to be shaded without the light walk. Every
// shading model's scene entry reads the records through Shaders/meshscene.slang, the draw's index
// arriving as its first instance.
//
// No D3D or engine type appears here, and nothing here knows retail content (README, Rules): the
// retail layer registers and changes what it imports. Design: docs/subsystems/renderer/ (M3.6, M5.2).
#ifndef RENDVK_GPUSCENE_GPUSCENE_H
#define RENDVK_GPUSCENE_GPUSCENE_H

#include "../Gfx/Device.h"
#include "../Material/Material.h"
#include "../Mesh/Mesh.h"
#include "../Scene/Scene.h"

#include <cstdint>
#include <vector>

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

// One part of a mesh: `indexCount` indices of one of the mesh's geometries from `firstIndex` on,
// each added to `vertexOffset`, drawn as a triangle list with `material`. Since M5.12 a mesh may have
// geometries besides its own (MeshDesc::extraGeometries): vertices that only some of its levels
// draw, such as thinned leaf cards or an impostor's quad.
struct Part
{
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    material::Instance material;
    uint32_t geometry = 0;  // 0: MeshDesc::geometry; k: MeshDesc::extraGeometries[k - 1]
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
    // More geometries its parts may draw from (Part::geometry, since M5.12); each must outlive the
    // mesh. The list is copied.
    const mesh::Geometry* const* extraGeometries = nullptr;
    uint32_t extraGeometryCount = 0;
    const Part* parts = nullptr;
    uint32_t partCount = 0;
    const Variant* variants = nullptr;
    uint32_t variantCount = 0;
    const Level* levels = nullptr;
    uint32_t levelCount = 0;
    const char* name = nullptr;  // for logs; copied
};

// Registers a mesh; its records reach the GPU before the next draw. Returns the null handle, after
// logging why, for a mesh without geometry, parts or variants, a variant or level outside its
// parts or levels, or a part of a geometry it does not have.
MeshId addMesh(const MeshDesc& desc);

// Removes a mesh and every instance of it. Its geometries are no longer read once the frames in
// flight are done.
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

// The layer an instance draws in. World instances are culled and drawn with the scene's camera.
// Overlay instances are drawn after the world, over a cleared depth (scene::overlay): what the
// viewer holds or sits in, drawn so the world never cuts into it. They are not culled and draw their
// variant's own parts, without levels; `overlay` ones with the scene's camera, `overlayView` ones
// with the overlay's own (its field of view and near plane).
enum class Layer : uint8_t
{
    world,
    overlay,
    overlayView,
};

// Lighting inputs for the whole instance, for content without baked inputs over its surface: the
// sun's visibility scales the sun, the sky's visibility multiplies the ambient occlusion. Both
// multiply the baked inputs, if any. 1 is open sky.
struct Visibility
{
    float sun = 1.0f;
    float sky = 1.0f;
};

// How an instance is culled by its size on screen, in each view (since M5.2). Its sphere is
// centred on the origin of its transform with `radius`; its distance d is that of the sphere's
// surface, sqrt(max(|centre - viewer|^2 - radius^2, 0)). With the view's zoom z (1 unmagnified),
// the instance draws fully while d^2 stays within (1 - fadeBand) t and is culled beyond
// (1 + fadeBand) t, where t = max(radius^2 z / size^2, z keepDistance^2): culled when its projected
// size, radius sqrt(z) / d, falls below `size`, unless it is within keepDistance sqrt(z). Between
// the two it fades, by a dither, without blending. A size of 0 culls nothing by size. Every view
// also culls what lies beyond its range plus the radius.
//
// An instance `byPixels` is also culled by its radius on screen in pixels (since M6.11): with the
// camera's projection p (pixels per unit at distance 1, so the resolution and the field of view
// count, zoom included) and the scene's minimum m (setMinPixels), it draws fully while d^2 stays
// within (1 - fadeBand) u and is culled beyond (1 + fadeBand) u, where u = (radius p / m)^2, fading
// between, and whichever of the two culls draws it less wins. Neither applies to an orthographic
// camera.
struct Cull
{
    float radius = 0.0f;
    float size = 0.0f;
    float keepDistance = 0.0f;
    float fadeBand = 0.2f;  // of t on either side of it; 0 for no fade
    bool byPixels = false;
};

// The smallest radius on screen, in the camera's pixels, at which an instance culled byPixels still
// draws fully (Cull); 2 at start-up, or BF2_REND_VK_CULL_PIXELS. A depth view multiplies it by its size scale. Values at or below
// 0 are ignored.
void setMinPixels(float pixels);
float minPixels();

struct InstanceDesc
{
    MeshId mesh;
    uint32_t variant = 0;
    const float* transform = nullptr;  // 16 floats, row vectors, affine; copied
    float opacity = 1.0f;              // multiplies alpha; below 1 the instance draws blended
    Baked baked;
    Layer layer = Layer::world;
    Visibility visibility;
    Cull cull;
    // A linear RGB multiplier on the base colour of everything the instance draws (since M5.6), and
    // on its transmission; the result is kept within 1.
    float tint[3] = {1.0f, 1.0f, 1.0f};
    bool hidden = false;               // registered but not drawn
    bool castsShadow = true;           // for the shadow views (M6)
    // Whether world decals (decals attached to no instance, Decal/Decal.h) project onto it (since
    // M5.8): ground-like content such as buildings and slabs. Decals attached to the instance itself
    // apply either way.
    bool worldDecals = false;
};

// Registers an instance of a live mesh; unless hidden, it draws from the next frame on, every
// frame, until it is hidden or removed. Its previous transform starts as its transform. Returns the
// null handle for a stale mesh, a variant the mesh does not have or no transform.
InstanceId addInstance(const InstanceDesc& desc);

void removeInstance(InstanceId instance);
bool alive(InstanceId instance);
// The layer a live instance draws in (since M6.7); false for a stale handle.
bool layer(InstanceId instance, Layer& out);
// Whether a live instance is shown (since M6.9: what owns a glare sprite); false for a stale or
// hidden one.
bool shown(InstanceId instance);
bool alive(MeshId mesh);

// Changes, each compared with what the scene holds. A transform set in a frame makes the transform
// held until then the previous one; an instance whose transform was not set in a frame has a
// previous transform equal to its transform in that frame. A variant the mesh does not have is
// ignored.
void setTransform(InstanceId instance, const float* transform);
void setVariant(InstanceId instance, uint32_t variant);
void setOpacity(InstanceId instance, float opacity);
void setBaked(InstanceId instance, const Baked& baked);
void setLayer(InstanceId instance, Layer layer);
void setCull(InstanceId instance, const Cull& cull);
// A hidden instance keeps everything it holds and draws again when shown.
void setHidden(InstanceId instance, bool hidden);
void setCastsShadow(InstanceId instance, bool castsShadow);
void setWorldDecals(InstanceId instance, bool worldDecals);

// World bounds (since M3.11): for an instance whose surface moves on its own (a jointed one), a box
// in world space around everything it draws, which culling and the level of detail then use in
// place of its variant's box placed by its transform. Null clears them.
void setWorldBounds(InstanceId instance, const float* boundsMin, const float* boundsMax);
void setVisibility(InstanceId instance, const Visibility& visibility);
// Three floats, InstanceDesc::tint.
void setTint(InstanceId instance, const float* tint);

// Joints (since M3.11). A geometry with joint indices (mesh::Usage::joints) is jointed: each vertex
// is placed by up to four of its instance's joints, weighted by its joint weights (one joint with
// weight 1 when the geometry has none), instead of by the instance's transform. Joints are affine
// transforms in world space, 16 floats each, row vectors, as transforms are; the instance's
// transform still places its variant's bounds for culling and its distance for the level of detail,
// so it should be the transform of the joint that carries the mesh's body. A joint index the
// instance does not have reads its transform. Each joint keeps the one before it, as transforms do.
// `count` joints are copied; a different count than before replaces them all.
void setJoints(InstanceId instance, const float* const* joints, uint32_t count);

// Texture transforms (since M3.11): affine 2 by 3 transforms of texture coordinates, six floats
// each, row by row: u' = t[0] u + t[1] v + t[2], v' = t[3] u + t[4] v + t[5]. A material that
// animates its texture coordinates (material::standard::Desc::animationSet) reads them, picked per
// vertex by the geometry's texture transform index (mesh::Usage::textureTransform). An index the
// instance does not have reads the identity.
void setTextureTransforms(InstanceId instance, const float* transforms, uint32_t count);

// A dry run (since M5.3), for checks that compare a source of changes with another: while one is
// open, every change above and addInstance compare with what the scene holds and call `report` for
// each that would change something (`what` names the change: "transform", "variant", "opacity",
// "baked", "layer", "cull", "hidden", "shown", "casts shadow", "bounds", "visibility", "joints",
// "texture transforms", "tint", or "added" with the null handle), and change nothing; addInstance returns
// the null handle. Dry runs do not nest.
using DryRunReport = void (*)(InstanceId instance, const char* what, void* user);
void beginDryRun(DryRunReport report, void* user);
void endDryRun();

// The number of changes made since the start (since M5.3): each call above and each addInstance
// that changed something counts one. A source of changes compares it before and after its work to
// learn whether that work changed the scene.
uint64_t changeCount();

// A transient instance stream (since M5.2): a run of the instance table that a producer on the GPU
// writes each frame, for content regenerated every frame (the scatter, mesh particles). Its
// instances are culled, levelled, binned and shaded as registered ones are, for the frame they are
// written in only. A stream lists the variants its writer may write (since M5.6: any number, of one
// mesh or several; each row names its mesh by MeshId::index and its variant), and reserves
// `capacity` rows: its bound on what it can draw, which each bin's space counts as that many rows of
// whichever listed variant puts the most parts in that bin. A row of a variant the stream does not
// list may find no space in its bins (counted as dropped draws). Each frame, after the
// scene's changes are uploaded and before the culling pass, the scene zeroes the stream's count and
// calls its writer, which records compute work on `cmd` that writes the instances (Shaders/
// streamrecord.slang, storeStreamInstance) to rows firstRow to firstRow + count - 1 and the count
// itself; rows past the count are not read. A writer sets each instance's previous transform, the
// one it had the frame before (the same transform for content that does not move), for motion.
struct StreamId
{
    uint32_t index = 0;
    uint32_t generation = 0;
    explicit operator bool() const { return generation != 0; }
};

// Where a writer writes, as bindless buffer indices and offsets.
struct StreamTarget
{
    uint32_t instanceBuffer = 0;  // the instance table, StreamInstance records
    uint32_t firstRow = 0;
    uint32_t capacity = 0;
    uint32_t countBuffer = 0;  // the stream's count: a word at countOffset, zero when the writer runs
    uint32_t countOffset = 0;
    uint64_t frame = 0;  // the scene's frame number
};

struct StreamVariant
{
    MeshId mesh;
    uint32_t variant = 0;
};

using StreamWriter = void (*)(gfx::CommandList& cmd, const StreamTarget& target, void* user);

struct StreamDesc
{
    const StreamVariant* variants = nullptr;  // copied
    uint32_t variantCount = 0;
    uint32_t capacity = 0;
    StreamWriter writer = nullptr;
    void* user = nullptr;        // handed to the writer
    const char* name = nullptr;  // for logs; copied
};

// Reserves a stream's rows. Returns the null handle, after logging why, for no variants, a stale
// mesh, a variant it does not have, no capacity or no writer. Removing any of its meshes removes the
// stream.
StreamId addStream(const StreamDesc& desc);
void removeStream(StreamId stream);

// Opaque parts are culled and drawn on the GPU: one indirect draw for each pipeline and index buffer
// in use, its draws in the order the culling pass wrote them; the parts whose material cuts out
// first write their depth alone in a prepass (Scene.h, kCutoutDepthPass), so that every opaque part
// is then shaded only where it is seen. Transparent ones (an instance whose
// opacity is below 1, or a blended material) are culled on the GPU too, sorted back to front by the
// distance of their instance's origin in one GPU sort, and drawn in that order by the one blended
// pipeline (Shaders/blended.slang), which picks each draw's model by the function its model
// registered (addBlendedModel); they blend premultiplied over what is drawn and test depth without
// writing it. An instance that fades by its size on screen (Cull) or between two levels is
// dithered, in either bucket.
//
// Overlay instances (Layer::overlay, overlayView) are their own bucket: opaque parts first, then
// transparent ones back to front, drawn with the scene's frame constants or, for overlayView, the
// ones the caller passes (scene::overlay).
//
// Water (since M5.11): a part whose material has an entry for the water pass (Scene.h, kWaterPass;
// the water surface model, Water/Water.h) is culled and binned as an opaque part, but its bins are
// drawn only by the water pass: shaded (`water`, with the depth read in place) and then into the
// depth alone (`waterDepth`, the model's kWaterDepthPass entry). Both draw the camera's draws of the
// frame's culling pass.
enum class Bucket : uint8_t
{
    opaque,
    transparent,
    overlay,
    water,
    waterDepth,
};

// Quad draws (since M5.9): a producer on the GPU keys its own draws into the blended list, so they
// sort with the transparent parts and are drawn by the one blended pipeline in their place. A quad
// record is a draw record (16 bytes) whose first word has kQuadRecord set; the blended pipeline
// draws it as one camera-facing quad of six vertices through the particles' path
// (Shaders/particledraw.slang, Particle/Particle.h), the only producer: the rest of the record is
// theirs. Neighbouring quad records after the sort are drawn as one draw of up to kQuadRun quads.
// The writer is called each frame during the culling pass, once for the camera's list and once for
// the overlay's (drawn in the overlay bucket after its parts, with the overlay's frame constants), and
// records compute work on `cmd` that appends to the target: a record at `records`, a key (larger
// first: ~asuint(distance) from the camera) at `keys` and the record's index as the value at
// `values`, each at the place it takes from the count word with an atomic add; a place at or past
// `capacity` is not written, and the writer adds one to the dropped word instead.
constexpr uint32_t kQuadRecord = 0x80000000u;
constexpr uint32_t kQuadRun = 64;

enum class QuadList : uint8_t
{
    world,    // the camera's view
    overlay,  // the overlay bucket's
};

struct QuadTarget
{
    QuadList list = QuadList::world;
    uint32_t records = 0;      // bindless buffer indices
    uint32_t keys = 0;
    uint32_t values = 0;
    uint32_t countBuffer = 0;  // the list's length at countOffset, the dropped count at countOffset + 4
    uint32_t countOffset = 0;
    uint32_t capacity = 0;
    const scene::View* view = nullptr;  // the camera; for the overlay, the camera the keys measure from
};

using QuadWriter = void (*)(gfx::CommandList& cmd, const QuadTarget& target, void* user);

// Sets the one quad writer (null: none).
void setQuadWriter(QuadWriter writer, void* user);

// Gives `model` its function in the one blended pipeline: `module`, a module the build lists in
// BF2_REND_VK_BLENDED_MODELS (RendVk.cmake), which defines <module>Texcoords and <module>Surface
// (Shaders/standardblended.slang is the pattern). A blended draw of a model without one is not
// drawn, logged once per model. Called when the model registers its scene entry.
void addBlendedModel(material::ModelId model, const char* module);

// A depth view (since M6.5): a view besides the camera's that the culling pass also runs for, whose
// draws write depth alone (a shadow map). Its frustum is its own; what is drawn there and in which
// form is the camera's: the range, the fade by size on screen and the level of detail are measured
// from the scene's camera with its projection and zoom, so an instance has the same form in every
// view, and a view only adds what its frustum holds. Blended parts are not drawn into a depth view,
// nor parts whose model has no entry for the depth view pass (Scene.h, kDepthViewPass); cut-out parts
// are, alpha-tested, and so are the dithered fades. Overlay instances are not.
struct DepthView
{
    scene::View view;          // its frustum and the projection its draws use
    // Multiplies every instance's cull size (Cull::size) in this view: above 1 an instance leaves
    // the view at a smaller distance than it leaves the camera's.
    float sizeScale = 1.0f;
    // Multiplies the error, in pixels, up to which a coarser level is drawn: above 1 the view takes
    // coarser levels nearer the camera than the camera's view does.
    float levelScale = 1.0f;
    bool castersOnly = true;  // only the instances that cast shadows (InstanceDesc::castsShadow)
};

// The most depth views a frame has (Scene.h).
constexpr uint32_t kMaxDepthViews = scene::kMaxDepthViews;

// Sets the frame's depth views (copied; at most kMaxDepthViews), which the next cull() culls after
// the camera's. Each frame starts with none (beginFrame).
void setDepthViews(const DepthView* views, uint32_t count);

// Settled casters (since M6.7). A cache of what casts shadows into a view that does not move (a
// light's faces, Lights/Lights.h) holds only the casters that hold still: an instance is settled
// once neither its transform nor a joint has changed for kSettleSeconds; it is a mover until then,
// from the moment it is added and again at every change. The culling pass reads the difference
// (LocalFace::mode).
constexpr double kSettleSeconds = 1.0;

// A world sphere around everything an instance draws: its world bounds when it has them, else its
// variant's box placed by its transform.
struct Sphere
{
    float centre[3] = {0.0f, 0.0f, 0.0f};
    float radius = 0.0f;
};

// The changes since the last call that a cache of settled casters must follow: a settled caster
// (shown in the world layer and casting shadows) that starts to move, is hidden, removed, changes
// its variant or layer or stops casting (the sphere it had), and an instance that settles as such a
// caster (the sphere it has now). Appended to `out`.
void takeCasterChanges(std::vector<Sphere>& out);

// The movers that cast shadows this frame (shown in the world layer, not settled), with their
// spheres, appended to `out`.
void movingCasters(std::vector<Sphere>& out);

// The sphere of a live instance; false for a stale handle.
bool sphere(InstanceId instance, Sphere& out);

// Local views (since M6.7): views of a light's surroundings, a cube face or a spot, drawn into
// rectangles of shared depth atlases. Every frame's views are culled together by one dispatch: an
// instance is tested against each light's sphere, then against the frustum of each of its faces,
// and its draws carry the face, whose vertex stage places them in the face's slot of its atlas
// (Shaders/meshscene.slang, meshLocalClip). Unlike the depth views, a local view takes its level of
// detail from the light's position with its own pixel scale, and fades nothing, so what it draws
// does not depend on where the camera is. Only world instances that cast shadows are drawn, not
// the transient streams; a light leaves out up to kLocalExcluded instances of its own.
constexpr uint32_t kLocalExcluded = 4;
constexpr uint32_t kLocalTargets = 2;  // the atlases a frame's faces are drawn into

// What a face draws (LocalFace::mode).
enum class LocalMode : uint8_t
{
    settled,  // the settled casters only: a cached face
    movers,   // the movers only: drawn over a copy of the cached face
    all,      // every caster: a face with no cache
};

struct LocalLight
{
    float position[3] = {0.0f, 0.0f, 0.0f};
    float range = 0.0f;
    // Pixels per metre of level error at a distance of 1 from the light (a face's side in texels
    // over twice the tangent of its half angle); 0 draws every instance's own parts.
    float levelScale = 0.0f;
    uint32_t firstFace = 0;  // its faces in setLocalViews' list
    uint32_t faceCount = 0;
    InstanceId excluded[kLocalExcluded];
};

struct LocalFace
{
    float planes[6][4];  // world space; inside where dot(p, xyz) + w >= 0 for all six
    uint32_t target = 0;  // the atlas, below kLocalTargets
    LocalMode mode = LocalMode::all;
};

// Sets the frame's local views (copied), which the next cull() culls after the camera's view and
// the depth views. Each frame starts with none (beginFrame).
void setLocalViews(const LocalLight* lights, uint32_t lightCount, const LocalFace* faces, uint32_t faceCount);

// Draws the draws of the faces of atlas `target` into the depth pass open on `cmd`, whose
// attachment is that atlas, each bin with its model's pipeline for Scene.h's kLocalDepthPass, the
// frame constants `frame` and the faces' records (Lights/Blocks.h, LocalFace, in setLocalViews'
// order) at byte `facesOffset` of the bindless buffer `faces`. Draws nothing in a frame whose cull()
// had no local views.
void drawLocal(gfx::CommandList& cmd, uint32_t target, const scene::FrameRef& frame, uint32_t faces,
               uint32_t facesOffset);

// Draws the local views dropped in a recent frame (read back like the statistics) for want of space
// in their bins; nonzero tells the owner its faces of that frame are incomplete.
uint32_t localDropped();

// Starts the frame: the changes made from here on are the frame's.
void beginFrame();

// Prepares the frame's draws, outside a pass on `cmd`, with the camera scene::begin set (it calls
// this before it opens the scene pass): uploads the changes, builds the overlay bucket, runs the
// culling pass over every instance for the camera and then for each depth view, and sorts the
// camera's blended list. Changes after it are drawn the next frame; later calls in the frame do
// nothing.
void cull(gfx::CommandList& cmd);

// Draws depth view `view`'s draws (setDepthViews' order) into the depth pass open on `cmd`, each bin
// with its model's pipeline for Scene.h's kDepthViewPass and the frame constants `frame` (the view's
// camera, scene::viewFrame). Draws nothing for a view the frame's cull() did not run.
void drawDepth(gfx::CommandList& cmd, uint32_t view, const scene::FrameRef& frame);

// Draws the bucket into the scene pass open on `cmd`, with its frame constants (the overlay bucket
// with `frame`, the others with the scene's). Draws nothing in a frame that cull() has not prepared.
void draw(gfx::CommandList& cmd, Bucket bucket, const scene::FrameRef* frame = nullptr);

// Whether any water bin has instances that may draw (since M5.11): the water pass has work.
bool drawsWater();

// Ends the frame: hands its counters to the device's timing (Device::addCount: "gpuscene <name>").
void endFrame();

// Whether the instance was drawn in the camera's view in a recent frame (since M5.8): its bit of
// the culling pass's visibility bits, read back without waiting, so up to three frames old (the
// README's decision of 2026-11-28). False for a stale handle, an overlay instance and before the
// first read-back.
bool wasVisible(InstanceId instance);

// The scene's tables as bindless buffer indices, for a pass that reads instances on the GPU (the
// decals' placement, M5.8). Valid after cull() in the frame; 0 for a table not made yet. Instance
// row i is 240 bytes from byte i * 240 (Shaders/meshscene.slang: the transform's columns, then at
// byte 120 the first data row and the joint count); a joint's transform is three 16-byte columns
// from data row firstJoint + joint * 6.
struct Tables
{
    uint32_t instanceBuffer = 0;
    uint32_t dataBuffer = 0;
    uint32_t instanceRows = 0;
};
Tables tables();

// Draws the own parts of `instance`'s variant (not its levels) into the pass open on `cmd`, each
// with its material's pipeline for the pass named `pass` and the frame constants `frame` (since
// M5.12: the impostors' bake, Impostor/Impostor.h, draws a hidden instance into its atlas this
// way). A part whose model has no entry for the pass is skipped. Its records must have reached the
// GPU: call it after cull() in the frame. Returns the parts drawn.
uint32_t drawInstance(gfx::CommandList& cmd, InstanceId instance, const char* pass, const scene::FrameRef& frame);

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

// The counts of the last frame drawn. The culling pass's counts (visible to crossfades) cover
// the opaque draws and are read back from the GPU without waiting, so they are those of a frame up
// to three frames earlier.
struct Stats
{
    uint32_t meshes = 0;
    uint32_t instances = 0;
    uint32_t shown = 0;              // instances not hidden
    uint32_t changedTransforms = 0;  // transforms set to a different value
    uint32_t visible = 0;            // opaque instances in the view, not culled by size
    uint32_t draws = 0;              // opaque draws
    uint32_t levelDraws = 0;         // of them, draws of a coarser level's parts
    uint64_t triangles = 0;          // in the opaque draws
    uint32_t fading = 0;             // visible instances drawn dithered by their size on screen
    uint32_t crossfades = 0;         // visible instances drawn in two levels
    uint32_t binDraws = 0;           // the space of the bins drawn: the most draws they can hold
    uint32_t transparentDraws = 0;   // blended draws (read back, like the culling pass's counts)
    uint32_t blendedDropped = 0;     // past the blended list's capacity
    uint32_t overlayDraws = 0;
    uint32_t joints = 0;             // joints set to a different value
    uint32_t bins = 0;               // indirect draws
    uint32_t prepassBins = 0;        // of those, in the cut-out prepass
    uint32_t streams = 0;            // live transient streams
    uint32_t streamRows = 0;         // the rows they reserve
    uint64_t uploadedBytes = 0;      // records uploaded
    // The depth views (since M6.5), read back like the culling pass's counts: their count this
    // frame, and over all of them the instances drawn, the draws and their triangles.
    uint32_t depthViews = 0;
    uint32_t depthVisible = 0;
    uint32_t depthDraws = 0;
    uint64_t depthTriangles = 0;
};
Stats stats();

} // namespace gpuscene
} // namespace rendvk

#endif // RENDVK_GPUSCENE_GPUSCENE_H
