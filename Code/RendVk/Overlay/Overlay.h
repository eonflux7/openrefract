// rend-rewrite M5.7: the ground overlay, what is painted onto the ground (roads, markings, pads),
// kept in clipmap levels around the viewer that the ground blends into its inputs (M5 decisions 5
// and 15).
//
// Each level is a kLevelSize square of texels holding colour, normal, roughness and coverage (two
// layers of two texture arrays, 8 bytes a texel); level 0's texel is kFinestTexel and each level's
// is twice the one before, as many levels as reach past the view's range. A level's window follows
// the viewer in steps of kSnap texels and scrolls toroidally: when it moves, only the rows and
// columns it uncovered are drawn, and a texel holds whatever world texel of the window falls on it
// modulo the size. Levels are drawn before the scene pass (update), at most kTexelsPerFrame texels a
// frame, finest first; a level past the budget keeps its window, and what it holds, until a later
// frame, so the ground never samples a texel its writers have not drawn.
//
// Writers are meshes drawn into the levels from above, in order. A mesh is a vertex range of the
// geometry pool read through attribute descriptions (positions, two texture coordinate sets and a
// coverage) and 16-bit indices, cut into pieces: each an index range with its bounds and a standard
// surface (Material/Standard.h), evaluated as on a mesh facing up: its base colour, normal and
// roughness are what the writer leaves, and its coverage is the vertex's times the surface's alpha (a
// blended surface's; 1 for an opaque one, 0 where a cut-out one clips). A writer is a mesh placed by
// a transform. Each level draws, for
// each of its changed rectangles, the pieces whose bounds reach it, blended over what lower writers
// left: colour and coverage "over", the normal and roughness alike, all premultiplied.
//
// The ground (Ground/Ground.h, draw) reads the view's block (viewBlock): for each pixel it takes the
// level whose texel matches the pixel's footprint across its narrower axis (the sampler's anisotropy
// covers the other) and that holds the point away from its window's edge, crossfading to the next
// level over the last texels before the edge and as the footprint grows, and blends the overlay into
// its base colour, normal and roughness by the coverage before lighting (Shaders/overlay.slang).
//
// Native (README, Rules): it knows no road; the retail layer turns roads into writers
// (Adapter/Roads.cpp, Import/StaticMesh.cpp). Not thread-safe: the render thread only. Design:
// docs/subsystems/renderer/ (M5.7).
#ifndef RENDVK_OVERLAY_OVERLAY_H
#define RENDVK_OVERLAY_OVERLAY_H

#include "../Gfx/Device.h"
#include "../Material/Material.h"

#include <cstdint>

namespace rendvk {
namespace scene {
struct View;
}
namespace overlay {

// Texels per side of a level.
constexpr uint32_t kLevelSize = 1024;
// Level 0's texel, metres.
constexpr float kFinestTexel = 0.02f;
// A window moves in steps of this many texels.
constexpr uint32_t kSnap = 16;
// The texels at a window's edge the ground does not sample (the anisotropic taps reach that far),
// and the texels before them over which a level hands over to the next.
constexpr float kEdgeTexels = 8.0f;
constexpr float kHandOverTexels = 32.0f;
// The most texels drawn in a frame (two whole levels); a level that needs more waits, except the
// first level a frame draws.
constexpr uint64_t kTexelsPerFrame = 2ull * kLevelSize * kLevelSize;

// Where an attribute lies in a mesh's vertex range: `offset` bytes from the range's start for vertex
// 0, `stride` bytes between vertices, decoded as `type` (Shaders/bindless.slang, loadElement). An
// unused type is absent.
struct Attribute
{
    uint32_t offset = 0;
    uint32_t stride = 0;
    gfx::VertexElement type = gfx::VertexElement::unused;
};

// A part of a mesh drawn with one material: `indexCount` indices from `firstIndex`, each added to
// `vertexOffset`, and the bounds of its vertices in the mesh's space.
struct Piece
{
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    material::Instance material;  // a standard surface; another model's instance is not drawn (logged)
    float boundsMin[3] = {0.0f, 0.0f, 0.0f};
    float boundsMax[3] = {0.0f, 0.0f, 0.0f};
};

struct MeshDesc
{
    gfx::PoolRange vertices;
    gfx::PoolRange indices;  // 16-bit
    Attribute position;
    Attribute texcoord[2];
    Attribute coverage;  // 0..1; absent: 1
    float positionScale[3] = {1.0f, 1.0f, 1.0f};  // what decoded positions are multiplied by
    float texcoordScale = 1.0f;                   // and texture coordinates
    const Piece* pieces = nullptr;
    uint32_t pieceCount = 0;
    const char* name = nullptr;  // for logs; copied
};

struct MeshId
{
    uint32_t index = 0;
    uint32_t generation = 0;
    explicit operator bool() const { return generation != 0; }
};

struct WriterId
{
    uint32_t index = 0;
    uint32_t generation = 0;
    explicit operator bool() const { return generation != 0; }
};

// Adds a mesh. Its ranges and materials are the caller's and must live until it is removed. Returns
// the null handle, after logging why, for a mesh without positions, indices or pieces.
MeshId addMesh(const MeshDesc& desc);
// Removes a mesh and every writer of it.
void removeMesh(MeshId mesh);
// Replaces a piece's material, and redraws where the mesh's writers lie.
bool setMaterial(MeshId mesh, uint32_t piece, material::Instance instance);

// Places a mesh: a vertex p of it lies at world (p, 1) times `transform`, a row vector times a 4 by 3
// matrix (12 floats, row by row: the three axes' images, then the translation). Writers of lower
// `order` are drawn first; those of equal order in the order they were added. Its rectangle of every
// level is redrawn. Returns the null handle for a stale mesh.
WriterId addWriter(MeshId mesh, const float transform[12], int64_t order);
void removeWriter(WriterId writer);

// Redraws every level whole, keeping what they hold until then: for materials whose blocks changed.
void invalidate();

// Off, the ground samples no overlay; the levels are kept and drawn on when it is on again.
void setEnabled(bool enabled);
bool enabled();

// The views the overlay is kept for. M5 keeps the main view's; a view that shades the ground adds
// its own.
enum class ViewSlot : uint32_t
{
    main = 0,
    count
};

// Moves and draws the levels of the main view `view` (its position and range), outside a pass.
// Called by the scene before its pass opens (scene::begin).
void update(gfx::CommandList& cmd, const scene::View& view);

// The view's block (Blocks.h, OverlayView) for this frame, as a bindless buffer index and a byte
// offset: what the ground's draw hands its pixels. False when the view has no overlay this frame
// (none drawn yet, switched off, no writers): the ground then reads none.
bool viewBlock(ViewSlot slot, uint32_t& buffer, uint32_t& offset);

// The counts of the frame (also in the timing file as "overlay <name>").
struct Stats
{
    uint32_t meshes = 0;
    uint32_t writers = 0;
    uint32_t levels = 0;
    uint64_t bytes = 0;         // the levels' memory
    uint32_t levelsDrawn = 0;   // levels that drew this frame
    uint32_t levelsWaiting = 0; // levels the budget held back
    uint64_t texels = 0;        // drawn this frame
    uint32_t draws = 0;
};
Stats stats();

// Hands the frame's counts to the device's timing. Called with the scene's frame end.
void endFrame();

// Makes the pipeline (scene::prepare) and destroys the levels (scene::release); the meshes and
// writers stay and are drawn again into new levels.
void prepare();
void release();

} // namespace overlay
} // namespace rendvk

#endif // RENDVK_OVERLAY_OVERLAY_H
