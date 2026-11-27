// rend-rewrite M2.7, M2.8: the world's draw queue and material records.
//
// The queued geometry renderers (static meshes since M2.7; bundled and skinned meshes in M3) add
// one draw per visible material while the ObjectDrawer walks the scene. A draw names its geometry
// (mesh::Geometry, in the geometry pool), its material record and its transform source; it is not a
// retail render queue entry, and no RenderQueue or RaShader takes part. The world half
// (Scene/BF2RenderWorld.inc) flushes the opaque bucket where retail flushes its world queues and the
// transparent bucket where retail flushes its transparency queue; a flush sorts the bucket, writes
// the frame's records into transient memory and draws them into the open scene pass with
// Shaders/mesh.slang, which reads everything through the bindless table (vertex pulling, no vertex
// layouts) and lights it with the frame's sun and sky (scene::Lighting) and the draw's lightmap.
// Records are rebuilt every frame from the walk; a persistent GPU scene can fill the same records
// later (README, decisions). No D3D or engine type appears here.
// Design: docs/rend-rewrite/ (M2.7, M2.8).
#ifndef RENDVK_QUEUE_QUEUE_H
#define RENDVK_QUEUE_QUEUE_H

#include "../Gfx/Device.h"
#include "../Mesh/Mesh.h"

#include <chrono>
#include <cstdint>

namespace rendvk {
namespace queue {

// A material's feature bits (Shaders/mesh.slang, kFeature*). The texture layers multiply in this
// order, in gamma space as the content is authored: base, times detail, times dirt's colour, then
// crack blended over by its alpha.
enum Feature : uint32_t
{
    featureBase = 1u << 0,
    featureDetail = 1u << 1,
    featureDirt = 1u << 2,
    featureCrack = 1u << 3,
    // Discard pixels whose alpha is below the record's alpha reference.
    featureAlphaTest = 1u << 4,
    // Alpha is the textures' alpha times the draw's opacity; without it, the opacity alone.
    featureTextureAlpha = 1u << 5,
    // Both faces are drawn (a pipeline choice, not read by the shader).
    featureTwoSided = 1u << 6,
};

// A material's texture layers.
enum Layer
{
    layerBase,
    layerDetail,
    layerDirt,
    layerCrack,
    kLayerCount,
};

// How a material is lit (Shaders/mesh.slang). Every model draws twice the light times the
// material's colour, as retail's static-mesh shaders do.
enum class Lighting : uint8_t
{
    // RaShaderSTM's vertex lighting: the sun's N.L, gated by the lightmap's green channel; the sky
    // colour times the sky term, scaled by its blue channel; the baked point lights' colour times
    // its red channel. Without a lightmap the channels are 0, 1, 1.
    staticMesh,
    // RaShaderLeaf: the tree sun with a wrapped N.L ((N.L + 0.6) / 1.4) plus the tree ambient,
    // both scaled by the draw's light scale (sun squared); alpha doubled.
    leaf,
    // RaShaderTrunkSTMDetail: the static sun's N.L plus the static sky colour as ambient, scaled
    // like the leaves'.
    trunk,
};

// What a material record holds. A layer's texture is sampled only when its feature is set; a
// null texture reads as the table's placeholder (opaque black). `texcoord` is the texture
// coordinate set each layer reads: the index of a texcoord element of the geometry
// (mesh::Element::index).
struct Material
{
    uint32_t features = 0;
    gfx::Texture textures[kLayerCount];
    uint8_t texcoord[kLayerCount] = {};
    float alphaRef = 127.0f / 255.0f;
    Lighting lighting = Lighting::staticMesh;
};

// The two buckets. Opaque draws are sorted to change state least; transparent ones back to front,
// blended over what is drawn, testing depth without writing it.
enum class Bucket : uint8_t
{
    opaque,
    transparent,
};

// One draw: indexed triangles of `geometry` with the material record `material` (from
// addMaterial, this frame) and the world matrix at `transform` (16 floats, D3D9's row-vector
// order; affine). Indices are read from `firstIndex` on, each added to `vertexOffset` (D3D9's base
// vertex). Draws that name the same transform source share one transform record; the matrix is
// read when the draw is added. The lighting inputs are the instance's: a baked lightmap read with
// texture coordinate set `lightmapSet` placed into its atlas (uv * offset.xy + offset.zw, after the
// geometry's texture-coordinate scale; a set outside 0 to 5, or a geometry without that set, draws
// without it), and the light scale the tree models apply.
struct Draw
{
    const mesh::Geometry* geometry = nullptr;
    uint32_t material = 0;
    const float* transform = nullptr;
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    bool strip = false;     // a triangle strip, else a triangle list
    float opacity = 1.0f;   // multiplies alpha
    float distance = 0.0f;  // from the camera, for ordering the transparent bucket
    Bucket bucket = Bucket::opaque;
    gfx::Texture lightmap;  // none: the static-mesh model's channels are 0, 1, 1
    uint8_t lightmapSet = 0;
    float lightmapOffset[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    float lightScale = 1.0f;
};

// Starts the frame's queue empty: drops draws, materials and transforms of an earlier frame that
// were not flushed.
void beginFrame();

// The index of the material record added for (`owner`, `variant`) this frame, or kNoMaterial.
// `owner` is the geometry renderer's own material object and `variant` whatever else the record
// depends on (the feature bits an instance chose).
constexpr uint32_t kNoMaterial = 0xFFFFFFFFu;
uint32_t findMaterial(const void* owner, uint32_t variant);

// Adds the material record for (`owner`, `variant`) and returns its index.
uint32_t addMaterial(const void* owner, uint32_t variant, const Material& material);

// Queues a draw. A draw without geometry, indices or transform is dropped.
void add(const Draw& draw);

// Draws the bucket's draws into the scene pass open on `cmd` (scene::begin) with the frame
// constants scene::frame() names, then empties the bucket. Does nothing for an empty bucket.
void flush(gfx::CommandList& cmd, Bucket bucket);

// Ends the frame's queue: empties both buckets without drawing what was not flushed (no scene this
// frame), and hands the frame's walk times (addWalkTime) to the device's timing.
void endFrame();

// Makes the pipelines and the sampler. Called with the scene's (scene::prepare); later calls do
// nothing.
void prepare();

// CPU time spent in a geometry renderer's walk filling the queue, added up over the frame and
// handed to the device at endFrame (Device::addCpuTime: the timing file's "cpu:<name>" item).
// `name` is a string literal.
void addWalkTime(const char* name, double ms);

// Adds the time of its scope to addWalkTime(name).
class WalkTimer
{
public:
    explicit WalkTimer(const char* name) : name_(name), start_(std::chrono::steady_clock::now()) {}
    ~WalkTimer()
    {
        addWalkTime(name_, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start_).count());
    }
    WalkTimer(const WalkTimer&) = delete;
    WalkTimer& operator=(const WalkTimer&) = delete;

private:
    const char* name_;
    std::chrono::steady_clock::time_point start_;
};

} // namespace queue
} // namespace rendvk

#endif // RENDVK_QUEUE_QUEUE_H
