// rend-rewrite M2.3, M2.8, M2.9, M2.10, M3.4, M6.4: the 3D scene's frame.
//
// The world draws into a linear RGBA16F colour target with a D32F reverse-Z depth target (cleared
// to 0, tested with greaterEqual), both the size of the swapchain. Since M6.4 two more targets go
// with the colour in every pass of the scene but the water's shading: the motion vectors (RG16F,
// written by every opaque surface: frame.slang, sceneMotion) and a mask (R8, where the blended draws
// and the water cover the scene). When the world is done, the anti-aliasing setting's work runs
// (Scene/AntiAliasing.h: the temporal resolve before the tonemap, SMAA after it), a tonemap pass
// writes the scene into the UNORM swapchain in gamma space, and the menu and HUD draw over it
// through the D3D9 stand-in as before. While temporal anti-aliasing is on, the scene's projection is
// jittered by a sub-pixel offset each frame (the frame constants' viewProjection; applyJitter for a
// pass that builds its own). Since M3.4 every value in the scene target is
// pre-exposed luminance (Light/Blocks.h); the exposure is EV100 14.5 (M6.10) unless BF2_REND_VK_EV100 or renderer.ev100 sets it. Shaders/frame.slang reads the frame's constants;
// Shaders/scene.slang holds the tonemap. No D3D or engine type appears here: the world half
// (Scene/BF2RenderWorld.inc) reads the camera from IRenderView and hands its matrices over.
// Design: docs/rend-rewrite/ (M2.3, M3.4).
#ifndef RENDVK_SCENE_SCENE_H
#define RENDVK_SCENE_SCENE_H

#include "../Gfx/Device.h"
#include "../Light/Blocks.h"
#include "../Fog/Blocks.h"

#include <chrono>
#include <cstdint>

namespace rendvk {
namespace scene {

// The scene targets' formats, for the pipelines of the passes that draw into them.
constexpr gfx::Format kColourFormat = gfx::Format::rgba16Float;
constexpr gfx::Format kDepthFormat = gfx::Format::d32Float;
// The colour targets every scene pass binds but the water's shading (M6.4), in order: the colour,
// the motion (frame.slang, sceneMotion: this frame's place less the last frame's, in texture
// coordinates, without the jitter) and the mask (how far the temporal resolve should trust this
// frame over its history: the blended draws' coverage, kept at its largest, and the water's share).
// Both are cleared to 0 when the scene begins.
constexpr gfx::Format kMotionFormat = gfx::Format::rg16Float;
constexpr gfx::Format kMaskFormat = gfx::Format::r8Unorm;
constexpr uint32_t kTargetCount = 3;
constexpr uint32_t kMotionTarget = 1;
constexpr uint32_t kMaskTarget = 2;
// What a pipeline writes besides the colour (describeTargets).
constexpr uint32_t kWritesMotion = 1u << kMotionTarget;
constexpr uint32_t kWritesMask = 1u << kMaskTarget;

// Gives a pipeline of a scene pass the scene's colour targets: their count and formats, the motion
// written as it is when `writes` has kWritesMotion, the mask kept at its largest when it has
// kWritesMask, and neither written otherwise. The colour's blend (blend[0]) is left as it is.
void describeTargets(gfx::PipelineDesc& pd, uint32_t writes);
// Reverse-Z: near is 1, far is 0; nearer fragments pass with greater depth.
constexpr gfx::CompareOp kDepthCompare = gfx::CompareOp::greaterEqual;
// The name of the scene pass for material pipelines (Material/Material.h, registerPass).
constexpr const char* kMaterialPass = "scene";
// The cut-out prepass: the scene pass's targets, depth written with the alpha test and no colour; and
// the pass that then shades those surfaces, testing depth equal without writing it, so each covered
// pixel is shaded once. A model that cuts out gives entries for both (GpuScene/GpuScene.h).
constexpr const char* kCutoutDepthPass = "scene cut-out depth";
constexpr const char* kCutoutShadePass = "scene cut-out shade";
// The water pass (M5.11, Water/Water.h): the surfaces shaded over the scene with the depth read-only
// and their own blend (dual-source: colour plus the scene times a transmittance), in a pass that binds
// the colour alone (shadeWater, M6.4); then their depth, written, with colour bound but not written
// and, since M6.4, the surfaces' motion and their share of the mask.
constexpr const char* kWaterPass = "scene water";
constexpr const char* kWaterDepthPass = "scene water depth";
// The depth views (M6.5, Scene/DepthViews.h): a depth target alone, written with the alpha test and
// the dither, reverse-Z as the scene's. A model whose surfaces cast shadows gives an entry for it
// (GpuScene/GpuScene.h, DepthView).
constexpr const char* kDepthViewPass = "depth view";
// The most depth views a frame has.
constexpr uint32_t kMaxDepthViews = 8;
constexpr gfx::Format kDepthViewFormat = gfx::Format::d32Float;
// The depth views' raster bias (M6.6), for the pipelines that draw into them: a slope-scaled bias
// away from the view (reverse-Z: negative), clamped to about half a metre of a shadow cascade's
// depth range. Receivers add a normal offset of their own (Shaders/shadow.slang).
float depthViewBiasSlope();
constexpr float kDepthViewBiasClamp = -0.0005f;
// The local views (M6.7, GpuScene.h and Lights/Lights.h): faces of the lights' shadows, drawn into
// slots of a depth atlas, every face of a frame in one pass with its own projection
// (Shaders/meshscene.slang, meshLocalClip). A model whose surfaces cast shadows gives an entry for
// it, depth alone with the alpha test and no dither.
constexpr const char* kLocalDepthPass = "local depth";
constexpr float kLocalDepthBiasClamp = -0.002f;
// The scene pass and the cut-out shading pass without the local lights (M6.7): the same targets and
// state, entries that leave the light walk out (Shaders/meshscene.slang, meshShade's localLit), and
// with it the registers it holds. The GPU scene's culling draws an instance no listed light reaches
// (LightReach) into its bins' twins with these pipelines; a model that lights gives entries for both
// (GpuScene/GpuScene.h).
constexpr const char* kUnlitPass = "scene unlit";
constexpr const char* kCutoutShadeUnlitPass = "scene cut-out shade unlit";

// The frame's listed local lights as the culling passes test them (M6.7, Shaders/lightreach.slang):
// a surface no light's sphere reaches is drawn with its unlit pipeline. Set by begin from the
// lights' frame (Lights/Lights.h) before the GPU scene's culling and the ground's selection.
struct LightReach
{
    uint32_t buffer = 0;  // bindless buffer of the lights' rows (Lights/Blocks.h, LocalLight); 0: none
    uint32_t offset = 0;  // byte offset of the first row
    uint32_t count = 0;
    float fadeDistance = 0.0f;  // the baked-fallback lights reach nothing farther from the camera
};
static_assert(sizeof(LightReach) == 16, "LightReach matches Shaders/lightreach.slang");
const LightReach& lightReach();

// The camera of one frame. Matrices are D3D9's: a row vector times the matrix, 16 floats row by
// row, and clip space with y up.
struct View
{
    float worldToView[16];
    float projection[16];      // reverse-Z
    float viewProjection[16];  // worldToView times projection
    float position[3];         // the camera in world space
    float nearPlane = 0.0f;
    float farPlane = 0.0f;     // the distance of the far plane, not near plus it
    // The view's magnification against its unmagnified field of view (1 unmagnified; above 1
    // zoomed in), for what scales with what the viewer looks at rather than with pixels (M4.5: the
    // terrain layers' fade). makeView leaves it 1; the caller sets it.
    float zoom = 1.0f;
    // The distance beyond which nothing draws in this view (M5.2; the GPU scene culls past it plus an
    // instance's radius). makeView sets it to the far plane's distance; the world half sets it to
    // retail's far plane, the level's view distance, and moves the projection's far plane out to twice
    // it (M6.8, withFarPlane), so the view ends on the range's sphere, in full fog (Fog/Fog.h). The
    // frame constants carry it for the air (frame.slang).
    float range = 0.0f;
};

// Builds the frame's view from the render view's world-to-view matrix (IRenderView's inverse view
// matrix), its D3D9 projection, and its near and far distances. A perspective projection is
// rebuilt as reverse-Z from the near and far distances and the projection's x and y scales; an
// orthographic one has its depth reversed (depth becomes 1 - depth).
View makeView(const float* worldToView, const float* projection, const float* cameraPosition,
              float nearPlane, float farPlane, bool orthographic);

// `view` with its far plane moved to `farPlane` (a distance, as View::farPlane), its range unchanged
// (M6.8: the scene's far plane lies beyond its range, so it never cuts inside it). A perspective
// view's depth rows and view-projection are rebuilt; an orthographic view is returned as it is.
View withFarPlane(const View& view, float farPlane);

// The view's six planes in world space: a point p is inside where dot(p, xyz) + w >= 0 for all of
// them (the GPU scene's and the ground's culling). From the columns of the view-projection (row
// vectors): clip x, y within w either way, and depth from 0 (reverse-Z far) to w (near). A
// perspective view whose range ends before its far plane gets a far plane at the range instead.
void viewPlanes(const View& view, float planes[6][4]);

// The view's pixels per unit at distance 1 along the swapchain's height (for an orthographic view,
// per unit), and whether it is a perspective view.
float pixelScale(const View& view, bool* perspective = nullptr);

// The frame's native light (M3.4): one directional sun and the environment's intensity
// (Light/Light.h). The retail layer converts the engine's light into it (readLighting).
struct Light
{
    float sunDirection[3] = {0.0f, 0.0f, 0.0f};    // the direction the light travels; zero for no sun
    float sunIlluminance[3] = {0.0f, 0.0f, 0.0f};  // lux, linear RGB, on a surface facing the sun
    float environmentIntensity = 0.0f;             // cd/m2 per unit of the environment's radiance
    float displayIntensity = 0.0f;                 // cd/m2 per unit of a colour shown as it is (fog, flare)
};

// The light of one frame, read by the world half.
struct Lighting
{
    Light light;
};

// The frame's light from the engine's light manager: the sun from the sky light's direction and the
// level's sun colour, and the environment's intensity, all zero without a light manager. Defined in
// SceneLight.cpp, the retail layer's conversion, which is built into the renderer image.
Lighting readLighting();

// The retail layer's light scale: the illuminance in lux that a retail light colour of 1 stands
// for (80,000, or BF2_REND_VK_SUN_LUX). readLighting converts the sun with it; the retail imports
// convert their other light colours with it (SceneLight.cpp).
float retailLux();

// The camera's exposure as EV100 (saturation-based, Light/Light.h): 14.5 unless BF2_REND_VK_EV100 or
// setEv100 (the console's renderer.ev100) sets it. Takes effect from the next begin().
float ev100();
void setEv100(float ev100);

// The frame constants of the open scene, as the bindless table's uniform-buffer index (M6.11,
// Shaders/frame.slang, loadFrame); 0 if there are none. Valid while the scene pass is open.
struct FrameRef
{
    uint32_t buffer = 0;  // the uniform-buffer index
    uint32_t offset = 0;  // its byte offset in the transient block; the shaders do not read it
};

// Starts the frame's scene: ends a pass the D3D9 stand-in left open, makes or resizes the targets,
// writes the frame constants (the camera of `view`, the light of `lighting`), runs the GPU scene's
// culling pass over the instances touched so far (gpuscene::cull) and opens the scene pass,
// clearing colour and depth. Returns the frame's command list with the pass open, its
// viewport the whole target with D3D9's depth range, or null if the scene cannot draw this frame
// (no device, the window has no area, a target could not be made; logged once per reason). A null
// return leaves the frame as it was: end() then does nothing.
gfx::CommandList* begin(const View& view, const Lighting& lighting);

// The constants of the scene begun last (frame.slang).
FrameRef frame();

// Starts the overlay inside the open scene (M3.11): writes frame constants for `view`, with the
// scene's light, into `frame`, and continues the scene's colour in a pass over a depth of the
// overlay's own, cleared (since M5.9; before, the world's depth was cleared), so the world's depth
// outlives the frame. What is drawn with them after this sits over the world. Returns false when the
// scene is not open this frame.
bool overlay(const View& view, FrameRef& frame);

// The frame constants of a view drawn outside the scene pass into a target of `width` by `height`
// (M5.12: an impostor's bake): its camera and the last scene's light, with no wind, froxel grid,
// decals, particles or water. Valid for the frame being built; null constants without a device.
FrameRef bakeFrame(const View& view, uint32_t width, uint32_t height);

// The frame constants of a depth view (M6.5, Scene/DepthViews.h) drawn into a target of `width` by
// `height`: its camera, without the jitter, and the scene begun last's light and wind, so the meshes
// sway in it as in the camera's view; no motion, froxel grid, decals, particles or water.
FrameRef viewFrame(const View& view, uint32_t width, uint32_t height);
// Lets the draws from here on read the world's depth (M5.9: the particles' softening; water later):
// the scene pass is ended and opened again with its depth read-only, which the frame constants'
// particle block names (Particle/Blocks.h, ParticleFrame::refs.x). Nothing drawn after it may write
// depth until overlay(). Returns false when the scene is not open; later calls in the frame do
// nothing.
bool readDepth();

// Lets the draws from here on write the world's depth again after readDepth() (M5.11: the water's
// depth stamp): the scene pass is ended and opened again with its depth writable. readDepth() then
// opens it read-only again. Returns false when the scene is not open.
bool writeDepth();

// Opens the water's shading pass (M6.4, kWaterPass): the colour alone, for its dual-source blend, and
// the world's depth read-only. writeDepth() or readDepth() then open the scene's passes again.
// Returns false when the scene is not open.
bool shadeWater();

// Whether the scene begun last continues the last frame (M6.4): the last frame drew the scene, not
// long ago, and the camera did not jump. When it does not, the motion is taken as none (the frame
// constants' previous matrices are this frame's) and the temporal history is dropped; a pass that
// keeps its own previous matrices (the sky dome) replaces them too.
bool hasPreviousFrame();

// Applies the frame's jitter (M6.4) to a world-to-clip matrix of the scene begun last, in Vulkan's clip
// space (y down), row-vector form, 16 floats row by row: the image moves by the jitter. Does nothing
// while temporal anti-aliasing is off.
void applyJitter(float* matrix);

// The scene's depth as the last frame left it, for passes before this frame's scene pass that read
// it (M5.9: the particles' collisions): the depth target (bindless index, read-only depth layout),
// that frame's camera and the world-to-clip matrix it was drawn with and its inverse (both columns,
// y down, as the frame constants hold them). `valid` is false before a first frame, after the
// targets were made again and in a frame the scene did not draw.
struct PreviousDepth
{
    bool valid = false;
    uint32_t depth = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    View view;
    float viewProjection[4][4];
    float clipToWorld[4][4];
};
const PreviousDepth& previousDepth();

// The light block of the scene begun last (Light/Blocks.h), as the frame constants hold it.
const light::gpu::LightFrame& light();

// The fog block of the scene begun last (M6.8, Fog/Blocks.h), as the frame constants hold it.
const fog::gpu::FogFrame& fog();

// The camera of the scene begun last, for a pass that builds its own matrices from the scene's
// projection (the sky dome, M2.10).
const View& view();

// Draws the debug views that are on (BF2_REND_VK_HEIGHTFIELD_DEBUG, BF2_REND_VK_GROUND_DEBUG) into
// the open scene pass, after the terrain.
void drawDebugViews(gfx::CommandList& cmd);

// The frame's command list with the scene pass open, for a pass drawn from inside a geometry
// renderer (the terrain's world pass, M2.9); null when begin() did not open the scene this frame.
gfx::CommandList* commands();

// Ends the scene pass, captures the environment if the sky asked for it (light::update), runs the
// temporal resolve when it is on, and tonemaps the scene into the swapchain, replacing everything in
// it: the bloom and the concussion, then AgX with its look after the exposure every pass has already
// applied (Post/Post.h); with SMAA on, into SMAA's target, which SMAA then writes into the swapchain
// (Scene/AntiAliasing.h); with the camera feed on, into the feed's input, which the feed writes into
// the swapchain. Does nothing if begin() did not open the scene this frame.
void end();

// Makes the scene's pipelines (the debug grid with BF2_REND_VK_SCENE_GRID, the
// material system's: material::prepare after registering the scene pass, the GPU scene's:
// gpuscene::prepare, the heightfield's, the ground's, texture composition's and the sky's). Called when
// the D3D9 stand-in has made its device, with the menu's pipelines; later calls do nothing.
void prepare();

// Destroys the scene's targets, the material buffer (material::release) and the GPU scene's buffers
// (gpuscene::release). Called when the D3D9
// stand-in's device is destroyed, before the graphics device goes; a later begin() makes the
// targets again.
void release();

// Adds `ms` of CPU time to the frame's "cpu:<name>" timing item (Device::addCpuTime); `name` is a
// string literal. Does nothing without a device or while timing is off.
void addCpuTime(const char* name, double ms);

// Adds the time of its scope to addCpuTime(name).
class CpuTimer
{
public:
    explicit CpuTimer(const char* name) : name_(name), start_(std::chrono::steady_clock::now()) {}
    ~CpuTimer()
    {
        addCpuTime(name_, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start_).count());
    }
    CpuTimer(const CpuTimer&) = delete;
    CpuTimer& operator=(const CpuTimer&) = delete;

private:
    const char* name_;
    std::chrono::steady_clock::time_point start_;
};

// Logs, once per name, that a world pass is not drawn by this renderer yet and which task ports
// it. Pass names are string literals.
void skip(const char* pass, const char* task);

} // namespace scene
} // namespace rendvk

#endif // RENDVK_SCENE_SCENE_H
