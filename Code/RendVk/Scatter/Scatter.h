// rend-rewrite M5.6: the scatter, ground cover generated on the GPU each frame.
//
// A layer is a density map over the world's x and z (its own origin and texel spacing, as the
// terrain's maps) and a list of types. A type is a mesh variant of the GPU scene with its rules: how
// many plants a square metre holds where the layer's density is 1, a scale range, how far it leans
// onto the ground's normal, the range of the ground's slope it grows on, how much of the ground's
// colour it takes (its ground tint) and how far it reaches.
//
// Each frame, before the culling pass, a compute pass (Shaders/scatter.slang) walks the cells of
// kCellSize metres around the viewer, one thread per cell and type. Each cell holds a fixed set of
// candidates, placed and kept by hashes of the cell's coordinates, so a plant stays where it is as
// the viewer moves. A candidate is kept with the probability the density map gives at its place,
// set on the heightfield's ground (Heightfield/Heightfield.h) with its normal, and dropped where the
// slope is outside its type's range. Each kept plant is one row of the scene's transient instance
// stream (GpuScene/GpuScene.h): the scene culls it for each view, picks its level and draws it with
// everything else. The scatter keeps nothing between frames.
//
// - Thinning: each plant draws out to its own distance, between the fade start and the range,
//   chosen by its hash; its cull size (radius over that distance) lets the scene's dithered fade
//   take it out there, so plants thin one by one, the same ones each time (decision 14).
// - Reach: the cells within the range in every direction (what M6's shadow views will see), and,
//   inside the view's frustum, the cells out to the range times the square root of the view's zoom,
//   since a zoomed view culls by projected size and so draws further.
// - The ground's inputs: the ground's colour at the plant's root, times the colour scale, becomes
//   its tint, mixed from white by its type's ground tint; the ground's baked sun and sky visibility
//   become its visibility. A missing map gives white and full visibility.
//
// The stream reserves an upper bound on the plants in reach (each type's density times its layer's
// peak coverage over the disc of its range, twice, for the zoomed wedge), at most kMaxRows; plants past it are counted and not
// drawn. It is made again, before the frame's culling, only when its variants change or it needs
// more rows; a smaller bound keeps the rows it has.
//
// Native (README, Rules): it knows no level format; the retail layer turns the undergrowth into
// layers and types (Adapter/Undergrowth.cpp). Not thread-safe: the render thread only. Design:
// docs/subsystems/renderer/ (M5.6).
#ifndef RENDVK_SCATTER_SCATTER_H
#define RENDVK_SCATTER_SCATTER_H

#include "../Gfx/Resources.h"
#include "../GpuScene/GpuScene.h"

#include <cstdint>

namespace rendvk {
namespace scatter {

// The side of a generation cell, metres.
constexpr float kCellSize = 4.0f;
// The most candidates a cell holds for one type; denser types are capped there.
constexpr uint32_t kMaxCandidates = 256;
// The most rows the stream reserves.
constexpr uint32_t kMaxRows = 65536;

// A texture over the world's x and z: texel (i, j) is centred at world x = originX + i * spacingX,
// z = originZ + j * spacingZ (rows along z), as the terrain surface's maps.
struct Map
{
    gfx::Texture texture;  // null: absent
    float originX = 0.0f;
    float originZ = 0.0f;
    float spacingX = 1.0f;  // world units per texel, above 0
    float spacingZ = 1.0f;
};

struct Type
{
    gpuscene::MeshId mesh;
    uint32_t variant = 0;
    float radius = 0.0f;        // of a sphere about the mesh's origin holding it at scale 1, swaying included
    float density = 1.0f;       // plants per square metre where the layer's density is 1
    float scale[2] = {1.0f, 1.0f};  // the smallest and largest uniform scale
    float slope[2] = {0.0f, 1.0f};  // the ground normal's y it grows between
    float normalAlign = 1.0f;   // 0 upright, 1 standing on the ground's normal
    float groundTint = 0.0f;    // 0 its own colour, 1 times the ground's colour
    float range = 0.0f;         // metres it reaches unzoomed; 0: the settings' range
};

struct LayerDesc
{
    Map density;  // the density in its first channel, 0..1, filtered linearly; outside it 0
    // The largest mean density over any disc of the layer's longest range, 0..1: what the stream's
    // bound counts the layer's types at. 1 when unknown.
    float peakCoverage = 1.0f;
    const Type* types = nullptr;
    uint32_t typeCount = 0;
    const char* name = nullptr;  // for logs; copied
};

struct LayerId
{
    uint32_t index = 0;
    uint32_t generation = 0;
    explicit operator bool() const { return generation != 0; }
};

// Adds a layer; its plants are generated from the next frame on. The textures are the caller's and
// must live until the layer is removed. Returns the null handle, after logging why, for a layer
// without a density map or types, or with a type of a stale mesh or variant.
LayerId addLayer(const LayerDesc& desc);
void removeLayer(LayerId layer);

// The ground the plants take their tint and visibility from.
struct Ground
{
    Map colour;               // linear colour through the texture's sRGB view
    float colourScale = 1.0f;  // what the colour is multiplied by before the tint mixes it in
    Map baked;                // the ground's baked lighting
    uint8_t sunChannel = gpuscene::kNoChannel;  // the sun's visibility; none: 1
    uint8_t skyChannel = gpuscene::kNoChannel;  // the sky's
};

// Sets the ground; compared with what the scatter holds, so a caller may hand it over every frame.
void setGround(const Ground& ground);

struct Settings
{
    float range = 50.0f;         // metres, unzoomed, for types without their own
    float fadeStart = 0.5f;      // the share of a type's range where its plants start to thin out
    float densityScale = 1.0f;   // multiplies every type's density (a quality setting)
    float rangeScale = 1.0f;     // multiplies every range (a quality setting)
    bool enabled = true;         // off: nothing is generated
};

void setSettings(const Settings& settings);
Settings settings();

// The counts of the last frame read back (up to three frames old): plants written, and plants past
// the stream's rows.
struct Stats
{
    uint32_t layers = 0;
    uint32_t types = 0;
    uint32_t rows = 0;        // the stream's capacity
    uint32_t written = 0;
    uint32_t overflow = 0;
};
Stats stats();

// Makes the stream again when the layers or the bound changed since the last frame. Called by the
// scene before its culling pass (scene::begin).
void update();

// Hands the frame's counts to the device's timing ("scatter <name>"). Called with the scene's frame end.
void endFrame();

// Drops the GPU objects the scatter made (its type table, its readbacks); the layers stay and the
// next frame makes them again. Called when the device goes (scene::release).
void release();

} // namespace scatter
} // namespace rendvk

#endif // RENDVK_SCATTER_SCATTER_H
