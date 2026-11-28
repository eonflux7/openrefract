// rend-rewrite M2.7, M3.5: the world's draw queue.
//
// Meshes are drawn through it with native material instances (Material/Material.h): a draw names
// its geometry (mesh::Geometry, in the geometry pool) and a triangle-list range of it, a material
// instance, its world transform, its opacity and the instance's baked inputs. The world half
// (Scene/BF2RenderWorld.inc) flushes the opaque bucket where the world is drawn and the
// transparent bucket after it; a flush sorts the bucket, writes the frame's geometry, transform and
// draw records into transient memory and draws each with its instance's pipeline for the scene
// pass. Every shading model's scene entry reads the records through Shaders/meshscene.slang
// (vertex pulling through the bindless table, no vertex layouts).
//
// Draws are added every frame by the geometry renderers' walks until the GPU scene (M3.6) holds the
// instances. No D3D or engine type appears here, and nothing here knows retail content (README,
// Rules). Design: docs/rend-rewrite/ (M2.7, M3.5).
#ifndef RENDVK_QUEUE_QUEUE_H
#define RENDVK_QUEUE_QUEUE_H

#include "../Gfx/Device.h"
#include "../Material/Material.h"
#include "../Mesh/Mesh.h"

#include <chrono>
#include <cstdint>

namespace rendvk {
namespace queue {

// The two buckets. Opaque draws are sorted to change state least and drawn with their instance's
// pipeline. Transparent ones (instances fading in or out) are sorted back to front and drawn with
// the blended form of their instance's pipeline, so they blend over what is drawn and test depth
// without writing it.
enum class Bucket : uint8_t
{
    opaque,
    transparent,
};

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

// One draw: indexed triangles (a triangle list) of `geometry` with the material instance
// `material`, placed by the world matrix at `transform` (16 floats, row vectors, affine). Indices
// are read from `firstIndex` on, each added to `vertexOffset`. Draws that name the same transform
// source share one transform record; the matrix is read when the draw is added.
struct Draw
{
    const mesh::Geometry* geometry = nullptr;
    material::Instance material;
    const float* transform = nullptr;
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    float opacity = 1.0f;   // multiplies alpha
    float distance = 0.0f;  // from the camera, for ordering the transparent bucket
    Bucket bucket = Bucket::opaque;
    Baked baked;
};

// Starts the frame's queue empty: drops draws and transforms of an earlier frame that were not
// flushed.
void beginFrame();

// Queues a draw. A draw without geometry, indices, transform or a live material instance, or whose
// model has no pipeline for the scene pass, is dropped (the material system logs the missing
// pipeline once).
void add(const Draw& draw);

// Draws the bucket's draws into the scene pass open on `cmd` (scene::begin) with the frame
// constants scene::frame() names, then empties the bucket. Does nothing for an empty bucket.
void flush(gfx::CommandList& cmd, Bucket bucket);

// Ends the frame's queue: empties both buckets without drawing what was not flushed (no scene this
// frame), and hands the frame's walk times (addWalkTime) to the device's timing.
void endFrame();

// Gives the standard surface (Material/Standard.h) its scene-pass entry, Shaders/standardscene.slang.
// Called with the scene's (scene::prepare), after the material system is prepared.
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
