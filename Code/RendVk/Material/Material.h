// rend-rewrite M3.3: the native material system.
//
// A shading model is a kind of surface with a typed parameter block (Material/Blocks.h) and shader
// entry points per pass. A material instance is one block of one model plus its pipeline state; it
// is created when content loads, lives in the material buffer (one GPU storage buffer, addressed in
// 16-byte rows) until its owner destroys it, and is never rebuilt per frame. Draws name an instance
// by its row address and draw with the pipeline of its model, pass and state.
//
// Models and passes are registered, not listed here: the native models register themselves
// (Material/Standard.h), the scene registers its passes, and code outside the native systems
// registers models of its own the same way, so this system never names them (README, Rules).
//
// Everything is shaded in linear space. Front faces are clockwise as the camera sees them, the
// winding of the engine's left-handed world. Material pipelines draw triangle lists.
//
// Not thread-safe; the renderer's thread only. No D3D or engine type appears here. Design:
// docs/rend-rewrite/ (M3.3).
#ifndef RENDVK_MATERIAL_MATERIAL_H
#define RENDVK_MATERIAL_MATERIAL_H

#include "../Gfx/Device.h"

#include <cstdint>

namespace rendvk {
namespace material {

enum class AlphaMode : uint8_t
{
    opaque,   // writes depth; alpha is 1
    cutout,   // writes depth; pixels below the material's cutoff are discarded
    blended,  // tests depth without writing it; premultiplied alpha over what is drawn
};
constexpr int kAlphaModes = 3;

// What a material's pipeline depends on besides its model and pass.
struct State
{
    AlphaMode alpha = AlphaMode::opaque;
    bool twoSided = false;  // both faces drawn; else back faces are culled
    // Whether decals project onto it (since M5.8, Decal/Decal.h): on by default; a blended material
    // never takes them. Not a pipeline input.
    bool decals = true;
};

using ModelId = uint16_t;
constexpr ModelId kNoModel = 0xFFFF;

// A model's shaders for one pass: the shader pack module and its entry points.
struct PassEntry
{
    const char* pass = nullptr;  // a registered pass's name
    const char* module = nullptr;
    const char* vertexEntry = "vsMain";
    const char* fragmentEntry = "psMain";  // null: no fragment stage (a depth-only pass)
};

struct ModelDesc
{
    const char* name = nullptr;  // unique; a string literal
    uint32_t blockBytes = 0;     // the parameter block's size, a multiple of 16
};

// A pass that material pipelines draw in: its targets' formats and its depth test. Blending, depth
// writes and culling come from the material's state, unless the pass turns colour or depth writes
// off for all of them (a depth prepass, and the shading pass that tests against it).
//
// How a pass's colour target is written (M6.4). `shaded`: as the first target, by the material's
// alpha mode, the pass's own blend or not at all (colourWrites). `plain`: as the entry writes it,
// without blending (the scene's motion vectors), and not by a pipeline of the blended alpha mode.
// `none`: bound, never written.
enum class TargetUse : uint8_t
{
    shaded,
    plain,
    none,
};

struct PassDesc
{
    const char* name = nullptr;  // unique; a string literal
    gfx::Format colourFormats[gfx::kMaxColourTargets] = {};
    uint32_t colourCount = 0;
    gfx::Format depthFormat = gfx::Format::undefined;
    gfx::CompareOp depthCompare = gfx::CompareOp::greaterEqual;
    bool colourWrites = true;  // false: the shaded targets are bound but never written
    bool depthWrites = true;   // false: depth is tested, never written
    // The pipelines' depth bias (gfx::PipelineDesc; M6.6: the shadow maps').
    float depthBiasConstant = 0.0f;
    float depthBiasSlope = 0.0f;
    float depthBiasClamp = 0.0f;
    // A pass that blends its own way (since M5.11: the water's dual-source blend) sets `ownBlend`:
    // `blend` then applies to every shaded target in place of the alpha mode's, and depth is
    // written only as depthWrites says.
    bool ownBlend = false;
    gfx::BlendState blend;
    TargetUse targets[gfx::kMaxColourTargets] = {};  // each target's use; all shaded by default
};

// Registers a model, or returns the one registered under the same name if its block size agrees.
// Returns kNoModel, after logging why, for a missing name or a block size that is 0, not a multiple
// of 16 or larger than 4096.
ModelId registerModel(const ModelDesc& desc);

// Registers a pass; a second registration of the same name replaces its formats. Pipelines already
// made for it stay as they were, so passes are registered before their pipelines are prepared.
void registerPass(const PassDesc& desc);

// Gives `model` its shaders for `entry.pass`, replacing earlier ones. Pipelines for the pair are
// made at once if the device and the pass exist, else by prepare().
void addEntry(ModelId model, const PassEntry& entry);

// Whether `model` has shaders for the pass named `pass` (since M5.11), without logging: for code that
// picks a pass by what a model offers.
bool hasEntry(ModelId model, const char* pass);

// The model's name, or null for an unknown id.
const char* modelName(ModelId model);

// A material instance. The default value is the null handle; a destroyed instance's handle stays
// stale.
struct Instance
{
    uint32_t index = 0;
    uint32_t generation = 0;  // 0 only for the null handle
    explicit operator bool() const { return generation != 0; }
};

// Creates an instance of `model` with its parameter block (`bytes` must be the model's block size)
// and pipeline state. The block is copied; it reaches the GPU before the next frame that draws.
// Returns the null handle, after logging why, for an unknown model or a wrong size. `name` (may be
// null) names the instance in logs.
Instance create(ModelId model, const State& state, const void* block, uint32_t bytes, const char* name = nullptr);

// Replaces an instance's parameter block (same size). The frames in flight keep the old one; the
// next frame drawn reads the new one. Returns false, after logging why, for a stale handle or a
// wrong size.
bool update(Instance instance, const void* block, uint32_t bytes);

// Frees an instance. Its rows are reused for a later instance, so nothing may draw it afterwards.
// Destroying the null or a stale handle does nothing.
void destroy(Instance instance);

// The instance's address in the material buffer, in rows (Blocks.h, kRowBytes): a shader reads its
// block at byte address * 16 of buffer(). ~0u for a stale handle.
uint32_t address(Instance instance);
// The instance's block as last created or updated (its model's blockBytes), for copying it elsewhere
// (M6.11); null for a stale handle. Valid until the next create, update or destroy.
const void* block(Instance instance);
ModelId model(Instance instance);
State state(Instance instance);

// The material buffer's bindless index, for the frame being built: read it each frame, since the
// buffer moves when it grows. 0 (the zeroed placeholder) before prepare().
uint32_t buffer();

// The pipeline of `model` in `pass` with `state`, made by prepare() or addEntry(); the null handle,
// logged once per triple, if the model has no entry for the pass.
gfx::Pipeline pipeline(ModelId model, const char* pass, const State& state);

// Uploads the blocks created or changed since the last call. Called when the scene begins
// (scene::begin), before anything draws.
void flush();

// Called with the scene's (scene::prepare), when the graphics device exists: makes the material
// buffer, uploads every live instance and makes the pipelines of every model, pass and state, then
// runs the start-up check once (Material/Check.cpp), which aborts the client if C++ and the shaders
// do not agree on the blocks. Later calls do nothing until release().
void prepare();

// Destroys the material buffer and forgets the pipelines (the device keeps those). Instances stay
// alive with their blocks; prepare() uploads them again. Called when the D3D9 stand-in's device is
// destroyed (scene::release).
void release();

// A colour texture's table index through its sRGB view, for a model's block. 0 (absent) for the
// null texture, and, logged with `name` (may be null) and `what`, for a texture whose format has no
// sRGB form or without a graphics device.
uint32_t colourDescriptor(gfx::Texture texture, const char* name, const char* what);

// Counts for the load log.
struct Stats
{
    uint32_t models = 0;
    uint32_t instances = 0;
    uint32_t rows = 0;          // rows in use by live instances
    uint32_t capacityRows = 0;  // rows the buffer holds
    uint32_t pipelines = 0;
};
Stats stats();

} // namespace material
} // namespace rendvk

#endif // RENDVK_MATERIAL_MATERIAL_H
