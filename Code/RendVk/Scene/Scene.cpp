// rend-rewrite M2.3, M2.8, M2.9, M3.4: the 3D scene's frame; see Scene.h.
#include "Scene.h"

#include "../D3D9Off/Bridge.h"
#include "../Light/Light.h"
#include "AntiAliasing.h"
#include "DepthViews.h"
#include "../Decal/Decal.h"
#include "../Froxel/Froxel.h"
#include "../Material/Material.h"
#include "../GpuScene/GpuScene.h"
#include "../Ground/Ground.h"
#include "../Heightfield/Heightfield.h"
#include "../Impostor/Impostor.h"
#include "../Particle/Particle.h"
#include "../Scatter/Scatter.h"
#include "../Overlay/Overlay.h"
#include "../Texture/Compose.h"
#include "../Texture/Coverage.h"
#include "../Water/Water.h"
#include "../Wind/Wind.h"
#include "../Shadow/Shadow.h"
#include "../Lights/Lights.h"
#include "../Fog/Fog.h"
#include "../Glare/Glare.h"
#include "../Post/Post.h"
#include "../Sky/Sky.h"
#include "ParticleTest.h"
#include "Spheres.h"

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

namespace rendvk {
namespace scene {

namespace {

// Shaders/frame.slang, FrameConstants.
struct FrameConstants
{
    float viewProjection[4][4];  // columns; y flipped into Vulkan's clip space
    float worldToView[4][4];     // columns
    float cameraPosition[4];
    float depth[4];              // near, far
    float target[4];             // width, height, 1 / width, 1 / height
    float previousViewProjection[4][4];  // the last frame's, unjittered (M6.4)
    float temporal[4];           // jitter in texture coordinates, the dither's offset
    light::gpu::LightFrame light;
    wind::gpu::WindState wind;
    wind::gpu::WindState previousWind;
    froxel::gpu::FroxelGrid froxel;
    decal::gpu::DecalFrame decals;
    particle::gpu::ParticleFrame particles;
    water::gpu::WaterFrame water;
    shadow::gpu::ShadowFrame shadow;
    lights::gpu::LocalLightFrame localLights;  // M6.7
    fog::gpu::FogFrame fog;                    // M6.8
};
static_assert(sizeof(FrameConstants) == 656 + sizeof(shadow::gpu::ShadowFrame) + sizeof(lights::gpu::LocalLightFrame) +
                                            sizeof(fog::gpu::FogFrame),
              "FrameConstants matches frame.slang");
static_assert(offsetof(FrameConstants, temporal) == 240, "frame.slang, kFrameTemporalOffset");

// Shaders/scene.slang, Push.
struct Push
{
    uint32_t scene;
    uint32_t frameBuffer;
    uint32_t frameOffset;
    float height;
};

// A camera that moved further than this in a frame cut to another view (M6.4): the motion and the
// temporal history are not carried over. So is a frame that follows the last scene by more than
// kCutSeconds (a menu, a load).
constexpr float kCutDistance = 50.0f;
constexpr double kCutSeconds = 0.25;

// The scene's passes (M6.4): which is open, for the calls that open another.
enum class Pass : uint8_t
{
    main,        // begin(): depth written
    blended,     // readDepth(): depth read-only
    water,       // shadeWater(): the colour alone, depth read-only
    waterDepth,  // writeDepth(): depth written again
    overlay,     // overlay(): the overlay's own depth
};

// The scene's clear colour (a display value, scaled when the scene begins): what shows where nothing is drawn, the sky dome included
// (a map without one, or a frame before it loads).
const gfx::Colour kClearColour{0.10f, 0.13f, 0.18f, 1.0f};

struct State
{
    gfx::Texture colour;
    gfx::Texture motion;  // M6.4 (kMotionFormat)
    gfx::Texture mask;    // M6.4 (kMaskFormat)
    gfx::Texture depth;
    gfx::Texture overlayDepth;  // the overlay's own (M5.9), so the world's depth outlives the frame
    uint32_t width = 0;
    uint32_t height = 0;
    bool pipelinesMade = false;  // preparePipelines ran with a device
    gfx::Pipeline grid;
    bool gridOn = false;
    float gridHeight = 0.0f;
    bool open = false;  // begin() opened the scene pass this frame
    Pass pass = Pass::main;  // the scene's pass open now (M6.4)
    FrameRef frame;
    View view;
    float viewProjection[4][4];  // the frame's, as the frame constants hold it
    particle::gpu::ParticleFrame particles{};  // the frame's, for the overlay's constants
    water::gpu::WaterFrame water{};            // likewise (M5.11)
    PreviousDepth previous;      // what the depth target holds from the last frame (M5.9)
    light::gpu::LightFrame light{};
    shadow::gpu::ShadowFrame shadow{};          // the frame's cascades (M6.6), for the overlay
    lights::gpu::LocalLightFrame localLights{};  // the frame's local lights (M6.7), likewise
    LightReach lightReach{};  // and what the culling passes test them by
    fog::gpu::FogFrame fog{};  // the frame's fog (M6.8), for the overlay and the sky
    wind::gpu::WindState wind{};          // this frame's (M5.4), for the overlay's constants
    wind::gpu::WindState previousWind{};
    float ev100 = 14.5f;  // M6.10: half a stop brighter than M3.4's 15, with the look

    // Motion (M6.4): this frame's world-to-clip matrices without the jitter (columns, as the frame
    // constants hold them), the last frame's, and the overlay's likewise.
    float unjittered[4][4];
    float previousViewProjection[4][4];
    float overlayUnjittered[4][4];
    float overlayPrevious[4][4];
    uint32_t overlayFrame = 0;  // `frames` when the overlay last drew; 0: never
    bool continues = false;  // hasPreviousFrame()
    bool drawn = false;      // a scene was drawn before (end())
    std::chrono::steady_clock::time_point lastEnd;
    float lastPosition[3] = {0.0f, 0.0f, 0.0f};
    float jitter[2] = {0.0f, 0.0f};  // this frame's, in pixels (aa::jitter)
    uint32_t frames = 0;
};

// The inverse of the 4 by 4 matrix `m` (columns as FrameConstants holds them, or rows: the inverse of
// the transpose is the transpose of the inverse). Zero when it has none.
void invert(const float m[4][4], float out[4][4])
{
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 8; ++c)
            a[r][c] = c < 4 ? double(m[r][c]) : (c - 4 == r ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c)
    {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[pivot][c]))
                pivot = r;
        if (std::fabs(a[pivot][c]) < 1e-30)
        {
            std::memset(out, 0, sizeof(float) * 16);
            return;
        }
        for (int k = 0; k < 8; ++k)
            std::swap(a[c][k], a[pivot][k]);
        const double scale = 1.0 / a[c][c];
        for (int k = 0; k < 8; ++k)
            a[c][k] *= scale;
        for (int r = 0; r < 4; ++r)
            if (r != c && a[r][c] != 0.0)
            {
                const double f = a[r][c];
                for (int k = 0; k < 8; ++k)
                    a[r][k] -= f * a[c][k];
            }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            out[r][c] = float(a[r][c + 4]);
}

State& state()
{
    static State s;
    return s;
}

void columns(const float* m, float out[4][4]);

// The camera part of the frame constants: `view` drawn into a target of `width` by `height`.
void writeCamera(FrameConstants& f, const View& view, uint32_t width, uint32_t height)
{
    float flipped[16];
    std::memcpy(flipped, view.viewProjection, sizeof(flipped));
    for (int row = 0; row < 4; ++row)
        flipped[row * 4 + 1] = -flipped[row * 4 + 1];  // D3D9 clip space has y up, Vulkan's down
    columns(flipped, f.viewProjection);
    columns(view.worldToView, f.worldToView);
    f.cameraPosition[0] = view.position[0];
    f.cameraPosition[1] = view.position[1];
    f.cameraPosition[2] = view.position[2];
    f.cameraPosition[3] = 1.0f;
    f.depth[0] = view.nearPlane;
    f.depth[1] = view.farPlane;
    f.depth[2] = view.range;
    f.depth[3] = 0.0f;
    f.target[0] = float(width);
    f.target[1] = float(height);
    f.target[2] = 1.0f / float(width);
    f.target[3] = 1.0f / float(height);
}

// Moves the frame constants' image by the frame's jitter (M6.4), after writeCamera: the matrix's x
// and y gain the jitter in clip units times w, and `temporal` records it in texture coordinates with
// the dither's offset.
void writeJitter(FrameConstants& f, const State& s, uint32_t width, uint32_t height)
{
    const float x = 2.0f * s.jitter[0] / float(width);
    const float y = 2.0f * s.jitter[1] / float(height);
    for (int i = 0; i < 4; ++i)
    {
        f.viewProjection[0][i] += x * f.viewProjection[3][i];
        f.viewProjection[1][i] += y * f.viewProjection[3][i];
    }
    f.temporal[0] = s.jitter[0] / float(width);
    f.temporal[1] = s.jitter[1] / float(height);
    // Interleaved gradient noise moved by this much a frame stays well spread (Jimenez 2014); the
    // anti-aliasing says over how many frames it moves.
    f.temporal[2] = 5.588238f * float(s.frames % aa::ditherPhases());
    f.temporal[3] = 0.0f;
}

// The colour attachments of a scene pass (M6.4): the colour, the motion and the mask, loaded, or
// cleared when `clear` (the colour to `clearColour`, the others to 0).
void bindTargets(gfx::PassDesc& pass, bool clear, const gfx::Colour& clearColour)
{
    const State& s = state();
    pass.colourCount = kTargetCount;
    pass.colour[0].texture = s.colour;
    pass.colour[kMotionTarget].texture = s.motion;
    pass.colour[kMaskTarget].texture = s.mask;
    for (uint32_t i = 0; i < kTargetCount; ++i)
        pass.colour[i].load = clear ? gfx::LoadOp::clear : gfx::LoadOp::load;
    pass.colour[0].clear = clearColour;
}

// Ends the open scene pass and opens `next` over the scene's targets: the world's depth, read-only
// unless `writeDepth`, the colour alone for the water's shading. False, the scene closed, when the
// pass is refused.
bool reopen(gfx::CommandList& cmd, Pass next, const char* name, bool writeDepth)
{
    State& s = state();
    cmd.endPass();
    gfx::PassDesc pass;
    pass.name = name;
    if (next == Pass::water)
    {
        pass.colourCount = 1;
        pass.colour[0].texture = s.colour;
        pass.colour[0].load = gfx::LoadOp::load;
    }
    else
        bindTargets(pass, false, gfx::Colour{});
    pass.depth.texture = s.depth;
    pass.depth.depthLoad = gfx::LoadOp::load;
    pass.depth.stencilLoad = gfx::LoadOp::load;
    pass.depth.readOnly = !writeDepth;
    if (!cmd.beginPass(pass))
    {
        cmd.endPass();  // logged by the graphics layer
        s.open = false;
        return false;
    }
    s.pass = next;
    return true;
}

void logOnce(bool& logged, const char* what)
{
    if (logged)
        return;
    logged = true;
    std::fprintf(stderr, "[rend-vk] scene: %s (logged once)\n", what);
    std::fflush(stderr);
}

// out = a * b, D3D9 row-vector matrices.
void multiply(const float* a, const float* b, float* out)
{
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
        {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += a[r * 4 + k] * b[k * 4 + c];
            out[r * 4 + c] = sum;
        }
}

// The columns of a row-vector matrix: output component j is dot(float4(p, 1), column[j]).
void columns(const float* m, float out[4][4])
{
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            out[j][i] = m[i * 4 + j];
}

// Makes the pipelines once the device exists. Returns false while it does not.
bool preparePipelines()
{
    State& s = state();
    gfx::Device* device = bridge::device();
    if (!device)
        return false;
    if (s.pipelinesMade)
        return true;
    s.pipelinesMade = true;

    if (const char* ev = std::getenv("BF2_REND_VK_EV100"))
    {
        s.ev100 = static_cast<float>(std::atof(ev));
        std::fprintf(stderr, "[rend-vk] scene: exposure EV100 %.2f (BF2_REND_VK_EV100)\n", s.ev100);
        std::fflush(stderr);
    }
    if (const char* grid = std::getenv("BF2_REND_VK_SCENE_GRID"))
    {
        s.gridOn = true;
        s.gridHeight = static_cast<float>(std::atof(grid));
        gfx::PipelineDesc pd;
        pd.name = "scene grid";
        pd.module = "scene";
        pd.vertexEntry = "gridVs";
        pd.fragmentEntry = "gridPs";
        describeTargets(pd, kWritesMotion);
        pd.depthFormat = kDepthFormat;
        pd.depthStencil.depthTest = true;
        pd.depthStencil.depthWrite = true;
        pd.depthStencil.depthCompare = kDepthCompare;
        pd.blend[0].enable = true;
        pd.blend[0].srcColour = pd.blend[0].srcAlpha = gfx::BlendFactor::srcAlpha;
        pd.blend[0].dstColour = pd.blend[0].dstAlpha = gfx::BlendFactor::invSrcAlpha;
        s.grid = device->createPipeline(pd);
        std::fprintf(stderr, "[rend-vk] scene: debug grid at y %.2f (BF2_REND_VK_SCENE_GRID)\n", s.gridHeight);
        std::fflush(stderr);
    }
    return true;
}

// Makes the targets at the swapchain's size, replacing targets of another size.
bool prepareTargets(gfx::Device& device, uint32_t width, uint32_t height)
{
    State& s = state();
    if (s.colour && s.motion && s.mask && s.depth && s.overlayDepth && s.width == width && s.height == height)
        return true;
    device.destroy(s.colour);
    device.destroy(s.motion);
    device.destroy(s.mask);
    device.destroy(s.depth);
    device.destroy(s.overlayDepth);
    s.colour = gfx::Texture();
    s.motion = gfx::Texture();
    s.mask = gfx::Texture();
    s.depth = gfx::Texture();
    s.overlayDepth = gfx::Texture();
    s.drawn = false;  // nothing to carry over (M6.4)

    gfx::TextureDesc colour;
    colour.format = kColourFormat;
    colour.usage = gfx::TextureUsage::colorTarget | gfx::TextureUsage::sampled;
    colour.width = width;
    colour.height = height;
    colour.name = "scene colour";
    gfx::TextureDesc depth = colour;
    depth.format = kDepthFormat;
    // Sampled since M5.9: read in place by the blended draws (readDepth) and by the next frame's
    // particle collisions (previousDepth).
    depth.usage = gfx::TextureUsage::depthTarget | gfx::TextureUsage::sampled;
    depth.name = "scene depth";
    s.previous.valid = false;
    gfx::TextureDesc overlayDepth = depth;
    overlayDepth.usage = gfx::TextureUsage::depthTarget;
    overlayDepth.name = "scene overlay depth";
    gfx::TextureDesc motion = colour;
    motion.format = kMotionFormat;
    motion.name = "scene motion";
    gfx::TextureDesc mask = colour;
    mask.format = kMaskFormat;
    mask.name = "scene mask";
    s.colour = device.createTexture(colour);
    s.motion = device.createTexture(motion);
    s.mask = device.createTexture(mask);
    s.depth = device.createTexture(depth);
    s.overlayDepth = device.createTexture(overlayDepth);
    if (!s.colour || !s.motion || !s.mask || !s.depth || !s.overlayDepth)
        return false;  // logged by the graphics layer
    s.width = width;
    s.height = height;
    std::fprintf(stderr, "[rend-vk] scene: targets %ux%u (RGBA16F colour, RG16F motion, R8 mask, D32F reverse-Z "
                 "depth)\n", width, height);
    std::fflush(stderr);
    return true;
}

void drawGrid(gfx::CommandList& cmd)
{
    State& s = state();
    if (!s.gridOn || !s.grid)
        return;
    Push push{0, s.frame.buffer, s.frame.offset, s.gridHeight};
    cmd.setPipeline(s.grid);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(6);
}

// Checks once that the scene's projection puts view-space points where the render view's own
// projection `original` does, with depth reversed: for points ahead of the camera from the near
// plane to the far plane, x/w and y/w must match and z/w must be 1 minus the original's. Logs the
// largest differences. (A world-space view-projection in floats adds rounding of its own near the
// camera, in both flavours alike; that is not what this checks.)
void checkProjection(const View& v, const float* original)
{
    static bool done = false;
    if (done || v.farPlane <= v.nearPlane)
        return;
    done = true;
    const float distances[] = {v.nearPlane, v.nearPlane * 1.01f, v.nearPlane * 4.0f, 10.0f,
                               v.farPlane * 0.5f, v.farPlane};
    double maxXy = 0.0, maxZ = 0.0;
    for (float d : distances)
        for (int i = -1; i <= 1; ++i)
            for (int j = -1; j <= 1; ++j)
            {
                const double p[4] = {d * 0.3 * i, d * 0.2 * j, d, 1.0};
                double a[4] = {}, b[4] = {};
                for (int c = 0; c < 4; ++c)
                    for (int k = 0; k < 4; ++k)
                    {
                        a[c] += p[k] * original[k * 4 + c];
                        b[c] += p[k] * v.projection[k * 4 + c];
                    }
                maxXy = std::max(maxXy, std::max(std::fabs(a[0] / a[3] - b[0] / b[3]), std::fabs(a[1] / a[3] - b[1] / b[3])));
                maxZ = std::max(maxZ, std::fabs((1.0 - a[2] / a[3]) - b[2] / b[3]));
            }
    const bool ok = maxXy < 1e-5 && maxZ < 1e-5;
    std::fprintf(stderr,
                 "[rend-vk] scene: reverse-Z projection %s the render view's: near %.3f far %.1f, largest "
                 "difference x/y %.2g, depth %.2g\n",
                 ok ? "matches" : "DOES NOT MATCH", v.nearPlane, v.farPlane, maxXy, maxZ);
    std::fflush(stderr);
}

} // namespace

void viewPlanes(const View& view, float planes[6][4])
{
    float column[4][4];
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            column[j][i] = view.viewProjection[i * 4 + j];
    for (int i = 0; i < 4; ++i)
    {
        planes[0][i] = column[3][i] + column[0][i];
        planes[1][i] = column[3][i] - column[0][i];
        planes[2][i] = column[3][i] + column[1][i];
        planes[3][i] = column[3][i] - column[1][i];
        planes[4][i] = column[3][i] - column[2][i];
        planes[5][i] = column[2][i];
    }
    // A perspective view whose range ends before its far plane (M6.8): the far plane is put at the
    // range along the view's axis, which never cuts inside the range's sphere, so what lies only
    // beyond the range is left out.
    if (view.projection[11] != 0.0f && view.range > 0.0f && view.range < view.farPlane)
        for (int i = 0; i < 4; ++i)
            planes[5][i] = (i == 3 ? view.range : 0.0f) - view.worldToView[i * 4 + 2];
}

float pixelScale(const View& view, bool* perspective)
{
    uint32_t width = 0, height = 0;
    if (gfx::Device* const device = bridge::device())
        device->swapchainExtent(width, height);
    // Row vectors: the y scale is row 1, column 1; a perspective projection puts view z into w.
    if (perspective)
        *perspective = view.projection[11] != 0.0f;
    return std::fabs(view.projection[5]) * 0.5f * float(height);
}

View withFarPlane(const View& view, float farPlane)
{
    View v = view;
    float* p = v.projection;
    if (p[11] == 0.0f || farPlane <= v.nearPlane)
        return v;  // orthographic, or no room
    const float range = farPlane - v.nearPlane;
    p[10] = -v.nearPlane / range;
    p[14] = v.nearPlane * farPlane / range;
    multiply(v.worldToView, v.projection, v.viewProjection);
    v.farPlane = farPlane;
    return v;
}

View makeView(const float* worldToView, const float* projection, const float* cameraPosition,
              float nearPlane, float farPlane, bool orthographic)
{
    View v;
    std::memcpy(v.worldToView, worldToView, sizeof(v.worldToView));
    std::memcpy(v.projection, projection, sizeof(v.projection));
    float* p = v.projection;
    if (orthographic)
    {
        // depth' = w - depth in clip space; w is 1 for an orthographic projection.
        for (int row = 0; row < 4; ++row)
            p[row * 4 + 2] = p[row * 4 + 3] - p[row * 4 + 2];
    }
    else
    {
        // D3D9's perspective has depth = F / (F - n) - n F / ((F - n) z); reverse-Z maps the near
        // plane to 1 and the far plane to 0: depth = -n / (F - n) + n F / ((F - n) z), with w = z.
        const float range = farPlane - nearPlane;
        p[2] = p[6] = 0.0f;
        p[10] = range > 0.0f ? -nearPlane / range : 0.0f;
        p[14] = range > 0.0f ? nearPlane * farPlane / range : nearPlane;
        p[11] = 1.0f;
        p[15] = 0.0f;
    }
    multiply(v.worldToView, v.projection, v.viewProjection);
    std::memcpy(v.position, cameraPosition, sizeof(v.position));
    v.nearPlane = nearPlane;
    v.farPlane = farPlane;
    v.range = farPlane;
    checkProjection(v, projection);
    return v;
}

gfx::CommandList* begin(const View& view, const Lighting& lighting)
{
    State& s = state();
    s.open = false;
    s.pass = Pass::main;
    gfx::Device* device = bridge::device();
    if (!device || !preparePipelines())
    {
        static bool logged = false;
        logOnce(logged, "no graphics device; the scene is not drawn");
        return nullptr;
    }
    material::flush();
    bridge::endPass();
    gfx::CommandList* cmd = device->beginFrame();
    if (!cmd)
        return nullptr;
    uint32_t width = 0, height = 0;
    device->swapchainExtent(width, height);
    if (width == 0 || height == 0)
        return nullptr;  // the window has no area; the frame draws nothing into the swapchain
    if (!prepareTargets(*device, width, height))
    {
        static bool logged = false;
        logOnce(logged, "the scene targets could not be made; the scene is not drawn");
        return nullptr;
    }

    const gfx::TransientAllocation constants = device->transient(sizeof(FrameConstants), 256);
    if (!constants)
        return nullptr;  // logged by the graphics layer
    // The motion (M6.4): this frame continues the last one unless the scene was not drawn lately or
    // the camera jumped; the anti-aliasing's setting is applied and its jitter advanced first.
    aa::beginFrame();
    aa::jitter(s.jitter[0], s.jitter[1]);
    ++s.frames;
    const auto now = std::chrono::steady_clock::now();
    const float dx = view.position[0] - s.lastPosition[0];
    const float dy = view.position[1] - s.lastPosition[1];
    const float dz = view.position[2] - s.lastPosition[2];
    s.continues = s.drawn && std::chrono::duration<double>(now - s.lastEnd).count() <= kCutSeconds &&
                  dx * dx + dy * dy + dz * dz <= kCutDistance * kCutDistance;
    std::memcpy(s.lastPosition, view.position, sizeof(s.lastPosition));

    FrameConstants f;
    writeCamera(f, view, width, height);
    std::memcpy(s.unjittered, f.viewProjection, sizeof(s.unjittered));
    std::memcpy(f.previousViewProjection, s.continues ? s.previousViewProjection : s.unjittered,
                sizeof(f.previousViewProjection));
    writeJitter(f, s, width, height);
    // The view's froxel grid and the decals its surfaces apply (M5.8).
    f.froxel = froxel::grid(view, width, height);
    f.decals = decal::frame();
    // The particles (M5.9), with the scene's depth, read while readDepth() holds it read-only.
    f.particles = particle::frame();
    f.particles.refs.x = device->descriptor(s.depth);
    s.particles = f.particles;
    // The water (M5.11): the cascades and the sun's visibility, with the scene's depth read in place.
    f.water = water::frame();
    f.water.refs.x = device->descriptor(s.depth);
    s.water = f.water;
    std::memcpy(s.viewProjection, f.viewProjection, sizeof(s.viewProjection));

    // The native light, pre-exposed (Light/Blocks.h).
    const Light& l = lighting.light;
    const float exposure = light::exposureFromEv100(s.ev100);
    light::gpu::LightFrame& lf = f.light;
    const bool sun = l.sunDirection[0] != 0.0f || l.sunDirection[1] != 0.0f || l.sunDirection[2] != 0.0f;
    lf.sunDirection = {l.sunDirection[0], l.sunDirection[1], l.sunDirection[2], sun ? 1.0f : 0.0f};
    lf.sunIlluminance = {l.sunIlluminance[0], l.sunIlluminance[1], l.sunIlluminance[2], 0.0f};
    lf.exposure = {exposure, 1.0f / exposure, l.environmentIntensity, l.displayIntensity};
    light::describe(lf);
    s.light = lf;
    // The sun's cascades (M6.6), fitted to the camera and handed to the depth views.
    shadow::beginFrame(view, l.sunDirection, f.shadow);
    s.shadow = f.shadow;
    // The local lights (M6.7): picked, their faces planned and handed to the GPU scene, found through
    // this view's grid.
    lights::beginFrame(view, width, height, f.viewProjection, f.worldToView[2], f.froxel, f.localLights);
    s.localLights = f.localLights;
    s.lightReach = LightReach{};
    if (f.localLights.list.buffers.x != 0)
        s.lightReach = LightReach{f.localLights.refs.x, f.localLights.refs.y, lights::listedCount(),
                                  f.localLights.fade.x};
    // The fog and the range's end (M6.8).
    f.fog = fog::frame(view.range, l.sunDirection, l.sunIlluminance);
    // The fog's colours are display colours; the sky and the surfaces take them in the environment's
    // units (Fog/Blocks.h).
    if (l.environmentIntensity > 0.0f && l.displayIntensity > 0.0f)
    {
        const float toEnvironment = l.displayIntensity / l.environmentIntensity;
        f.fog.colour.x *= toEnvironment;
        f.fog.colour.y *= toEnvironment;
        f.fog.colour.z *= toEnvironment;
        f.fog.sun.x *= toEnvironment;
        f.fog.sun.y *= toEnvironment;
        f.fog.sun.z *= toEnvironment;
    }
    s.fog = f.fog;
    // The wind (M5.4): this frame's and the last frame's.
    wind::frame(f.wind, f.previousWind);
    s.wind = f.wind;
    s.previousWind = f.previousWind;
    // The clear colour is a display value: its 1 becomes the luminance of a white diffuser facing
    // the sun.
    const float sunLuminance =
        0.2126f * l.sunIlluminance[0] + 0.7152f * l.sunIlluminance[1] + 0.0722f * l.sunIlluminance[2];
    const float displayScale = sunLuminance / 3.14159265f * exposure;
    std::memcpy(constants.data, &f, sizeof(f));
    s.frame.buffer = device->descriptor(constants.buffer);
    s.frame.offset = static_cast<uint32_t>(constants.offset);
    s.view = view;

    // The GPU scene's culling pass runs outside the scene pass, with this frame's camera (M3.9). Its
    // CPU side (the uploads of the frame's changes and the transparent and overlay lists) is the
    // timing file's "cpu:gpu scene cull" item.
    // The material spheres' test plant follows the camera (BF2_REND_VK_SPHERES, M5.4).
    spheres::update(view);
    // The scatter's stream, made again if its layers changed (M5.6).
    scatter::update();
    // The particles' simulation (M5.9), before the culling pass keys and streams them, against the
    // depth the last frame left.
    {
        const CpuTimer particleTimer("particles");
        particletest::update(view);
        particle::update(*cmd, view);
    }
    // The water's waves (M5.11), when the frame draws water; and its bodies' heights for the particles,
    // whose collisions of the next frame pass through them.
    {
        const CpuTimer waterTimer("water");
        water::update(*cmd, view);
    }
    // The frame's depth views (M6.5), culled after the camera's view.
    depthview::beginFrame(view, l.sunDirection);
    {
        const CpuTimer cullTimer("gpu scene cull");
        gpuscene::cull(*cmd);
    }
    // The decals placed with the scene's transforms and binned into the grid (M5.8).
    {
        const CpuTimer decalTimer("decals");
        decal::update(*cmd, view, s.frame, f.froxel);
    }
    // The local lights binned into the grid (M6.7).
    lights::bin(*cmd, s.frame, f.froxel);
    // The glare sprites' visibility against the depth the last frame left (M6.9).
    glare::update(*cmd, view);
    // The heightfield's work after a load (its normals, M4.2), outside the pass too.
    heightfield::update(*cmd);
    // The ground's quadtree after a load, and the main view's node list (M4.4).
    {
        const CpuTimer groundTimer("ground select");
        scene::View depthViews[kMaxDepthViews];
        const uint32_t depthCount = std::min(depthview::count(), kMaxDepthViews);
        for (uint32_t i = 0; i < depthCount; ++i)
            depthViews[i] = depthview::views()[i].scene.view;
        ground::update(*cmd, view, depthViews, depthCount);
    }
    // Textures composed since the last frame (the terrain's world-space maps, M4.3).
    compose::update(*cmd);
    // Cut-out textures queued for coverage-preserving mips since the last frame (M5.4).
    // Impostors queued since the last frame (M5.12), drawn from the scene's records uploaded above;
    // before the coverage step, which keeps their alpha's coverage.
    impostor::update(*cmd);
    coverage::update(*cmd);
    // The ground overlay's levels around the camera (M5.7), which the ground's draw reads.
    {
        const CpuTimer overlayTimer("overlay update");
        overlay::update(*cmd, view);
    }
    // The depth views' passes (M6.5), before the scene's, which may read them; the lights' faces (M6.7).
    depthview::draw(*cmd);
    lights::draw(*cmd);

    gfx::PassDesc pass;
    pass.name = "scene";
    const float clearScale = displayScale > 0.0f ? displayScale : 1.0f;
    bindTargets(pass, true, gfx::Colour{kClearColour.r * clearScale, kClearColour.g * clearScale,
                                        kClearColour.b * clearScale, 1.0f});
    pass.depth.texture = s.depth;
    pass.depth.depthLoad = gfx::LoadOp::clear;
    pass.depth.clearDepth = 0.0f;  // reverse-Z: the far plane
    if (!cmd->beginPass(pass))
    {
        cmd->endPass();  // a refused pass still counts as open; logged by the graphics layer
        return nullptr;
    }
    s.open = true;
    drawGrid(*cmd);
    spheres::draw(*cmd, view, s.frame);
    return cmd;
}

FrameRef frame()
{
    return state().frame;
}

FrameRef bakeFrame(const View& view, uint32_t width, uint32_t height)
{
    State& s = state();
    FrameRef out;
    gfx::Device* const device = bridge::device();
    if (!device)
        return out;
    const gfx::TransientAllocation constants = device->transient(sizeof(FrameConstants), 256);
    if (!constants)
        return out;  // logged by the graphics layer
    FrameConstants f{};
    writeCamera(f, view, width, height);
    std::memcpy(f.previousViewProjection, f.viewProjection, sizeof(f.previousViewProjection));
    f.light = s.light;
    std::memcpy(constants.data, &f, sizeof(f));
    out.buffer = device->descriptor(constants.buffer);
    out.offset = static_cast<uint32_t>(constants.offset);
    return out;
}

FrameRef viewFrame(const View& view, uint32_t width, uint32_t height)
{
    State& s = state();
    FrameRef out;
    gfx::Device* const device = bridge::device();
    if (!device)
        return out;
    const gfx::TransientAllocation constants = device->transient(sizeof(FrameConstants), 256);
    if (!constants)
        return out;  // logged by the graphics layer
    FrameConstants f{};
    writeCamera(f, view, width, height);
    std::memcpy(f.previousViewProjection, f.viewProjection, sizeof(f.previousViewProjection));
    f.light = s.light;
    f.wind = s.wind;
    f.previousWind = s.wind;
    std::memcpy(constants.data, &f, sizeof(f));
    out.buffer = device->descriptor(constants.buffer);
    out.offset = static_cast<uint32_t>(constants.offset);
    return out;
}

bool overlay(const View& view, FrameRef& out)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gfx::CommandList* const cmd = s.open && device ? device->beginFrame() : nullptr;
    if (!cmd)
        return false;
    const gfx::TransientAllocation constants = device->transient(sizeof(FrameConstants), 256);
    if (!constants)
        return false;  // logged by the graphics layer
    FrameConstants f;
    writeCamera(f, view, s.width, s.height);
    // Its motion from its own last view (M6.4), and the scene's jitter.
    std::memcpy(s.overlayUnjittered, f.viewProjection, sizeof(s.overlayUnjittered));
    // The last view counts only if the overlay drew in the last frame.
    const bool overlayContinues = s.continues && s.overlayFrame != 0 && s.overlayFrame + 1 == s.frames;
    std::memcpy(f.previousViewProjection, overlayContinues ? s.overlayPrevious : s.overlayUnjittered,
                sizeof(f.previousViewProjection));
    std::memcpy(s.overlayPrevious, s.overlayUnjittered, sizeof(s.overlayPrevious));
    s.overlayFrame = s.frames;
    writeJitter(f, s, s.width, s.height);
    // The overlay has no grid: decals are the camera's. Its particles are not softened: its depth is
    // being written.
    f.froxel = froxel::gpu::FroxelGrid{};
    f.decals = decal::gpu::DecalFrame{};
    f.particles = s.particles;
    f.particles.refs.x = 0;
    f.water = s.water;
    f.water.refs.x = 0;
    f.light = s.light;
    f.wind = s.wind;
    f.previousWind = s.previousWind;
    // The overlay's meshes sit in the world (the main view's matrix): they read the world's shadows,
    // and its local lights through the camera's grid (M6.7).
    f.shadow = s.shadow;
    f.localLights = s.localLights;
    f.fog = s.fog;
    std::memcpy(constants.data, &f, sizeof(f));
    out.buffer = device->descriptor(constants.buffer);
    out.offset = static_cast<uint32_t>(constants.offset);
    // Since M5.9 the overlay draws over a depth of its own, cleared to the far plane (reverse-Z), in a
    // pass of its own: the world's depth stays as the world left it.
    cmd->endPass();
    gfx::PassDesc pass;
    pass.name = "scene overlay";
    bindTargets(pass, false, gfx::Colour{});
    pass.depth.texture = s.overlayDepth;
    pass.depth.depthLoad = gfx::LoadOp::clear;
    pass.depth.clearDepth = 0.0f;
    if (!cmd->beginPass(pass))
    {
        cmd->endPass();  // logged by the graphics layer
        s.open = false;
        return false;
    }
    s.pass = Pass::overlay;
    return true;
}

bool readDepth()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gfx::CommandList* const cmd = s.open && device ? device->beginFrame() : nullptr;
    if (!cmd)
        return false;
    if (s.pass == Pass::blended)
        return true;
    return reopen(*cmd, Pass::blended, "scene blended", false);
}

bool writeDepth()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gfx::CommandList* const cmd = s.open && device ? device->beginFrame() : nullptr;
    if (!cmd)
        return false;
    if (s.pass == Pass::main || s.pass == Pass::waterDepth)
        return true;
    return reopen(*cmd, Pass::waterDepth, "scene water depth", true);
}

bool shadeWater()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gfx::CommandList* const cmd = s.open && device ? device->beginFrame() : nullptr;
    if (!cmd)
        return false;
    if (s.pass == Pass::water)
        return true;
    return reopen(*cmd, Pass::water, "scene water", false);
}

bool hasPreviousFrame()
{
    return state().continues;
}

void applyJitter(float* m)
{
    const State& s = state();
    if (s.width == 0 || s.height == 0)
        return;
    const float x = 2.0f * s.jitter[0] / float(s.width);
    const float y = 2.0f * s.jitter[1] / float(s.height);
    for (int row = 0; row < 4; ++row)
    {
        m[row * 4 + 0] += x * m[row * 4 + 3];
        m[row * 4 + 1] += y * m[row * 4 + 3];
    }
}

void describeTargets(gfx::PipelineDesc& pd, uint32_t writes)
{
    pd.colourCount = kTargetCount;
    pd.colourFormats[0] = kColourFormat;
    pd.colourFormats[kMotionTarget] = kMotionFormat;
    pd.colourFormats[kMaskTarget] = kMaskFormat;
    pd.blend[kMotionTarget] = gfx::BlendState();
    if ((writes & kWritesMotion) == 0)
        pd.blend[kMotionTarget].writeMask = 0;
    gfx::BlendState& mask = pd.blend[kMaskTarget];
    mask = gfx::BlendState();
    if ((writes & kWritesMask) != 0)
    {
        mask.enable = true;
        mask.srcColour = mask.dstColour = mask.srcAlpha = mask.dstAlpha = gfx::BlendFactor::one;
        mask.colourOp = mask.alphaOp = gfx::BlendOp::max;
    }
    else
        mask.writeMask = 0;
}

const PreviousDepth& previousDepth()
{
    return state().previous;
}

const light::gpu::LightFrame& light()
{
    return state().light;
}

const fog::gpu::FogFrame& fog()
{
    return state().fog;
}

const View& view()
{
    return state().view;
}

void drawDebugViews(gfx::CommandList& cmd)
{
    heightfield::drawDebug(cmd, frame(), state().view.position);
    ground::drawDebug(cmd, frame());
}

gfx::CommandList* commands()
{
    gfx::Device* const device = bridge::device();
    return state().open && device ? device->beginFrame() : nullptr;
}

void end()
{
    State& s = state();
    if (!s.open)
        return;
    s.open = false;
    gfx::Device* device = bridge::device();
    gfx::CommandList* cmd = device ? device->beginFrame() : nullptr;
    if (!cmd)
        return;
    cmd->endPass();
    // What the depth target now holds, the world's (the overlay has its own), for the next frame's
    // passes before its scene (M5.9).
    PreviousDepth& p = s.previous;
    p.valid = true;
    p.depth = device->descriptor(s.depth);
    p.width = s.width;
    p.height = s.height;
    p.view = s.view;
    std::memcpy(p.viewProjection, s.viewProjection, sizeof(p.viewProjection));
    invert(s.viewProjection, p.clipToWorld);
    light::update(*cmd);

    // The motion's last frame is this one (M6.4).
    std::memcpy(s.previousViewProjection, s.unjittered, sizeof(s.previousViewProjection));
    s.drawn = true;
    s.lastEnd = std::chrono::steady_clock::now();

    // The anti-aliasing (M6.4): the temporal resolve gives the tonemap its history to read; SMAA and
    // the sharpening take the tonemap's output. The picture after the scene (M6.10, Post/Post.h): the
    // bloom and the concussion on the resolved light, the tonemap, and the camera feed last, from the
    // target the passes before it wrote instead of the swapchain.
    aa::FrameInputs in;
    in.colour = s.colour;
    in.motion = s.motion;
    in.mask = s.mask;
    in.depth = s.depth;
    in.width = s.width;
    in.height = s.height;
    in.jitter[0] = s.jitter[0];
    in.jitter[1] = s.jitter[1];
    in.nearPlane = s.view.nearPlane;
    in.farPlane = s.view.farPlane;
    in.reset = !s.continues;
    in.output = post::output(s.width, s.height);
    const gfx::Texture source = aa::resolve(*cmd, in);
    const gfx::Texture tonemapTarget = aa::tonemapTarget(s.width, s.height);
    if (!post::tonemap(*cmd, source, s.width, s.height, tonemapTarget ? tonemapTarget : in.output))
        return;
    aa::finish(*cmd, in);
    post::end(*cmd);
    // The depth views' debug inset (M6.5), over the finished image; the lights' atlas (M6.7).
    depthview::endFrame(*cmd);
    lights::endFrame(*cmd);
}

void skip(const char* pass, const char* task)
{
    static std::set<const void*> logged;  // by address: the names are string literals
    if (!logged.insert(pass).second)
        return;
    std::fprintf(stderr, "[rend-vk] world: %s is not drawn yet (%s) (logged once)\n", pass, task);
    std::fflush(stderr);
}

void prepare()
{
    preparePipelines();
    aa::prepare();
    post::prepare();
    depthview::prepare();
    // The scene pass of material pipelines (Material/Material.h), registered before they are made.
    // Since M6.4 the scene's passes bind the motion and the mask too; the opaque surfaces write their
    // motion (the shading pass, not the cut-out prepass).
    {
        material::PassDesc pass;
        pass.name = kMaterialPass;
        pass.colourCount = kTargetCount;
        pass.colourFormats[0] = kColourFormat;
        pass.colourFormats[kMotionTarget] = kMotionFormat;
        pass.colourFormats[kMaskTarget] = kMaskFormat;
        pass.targets[kMotionTarget] = material::TargetUse::plain;
        pass.targets[kMaskTarget] = material::TargetUse::none;
        pass.depthFormat = kDepthFormat;
        pass.depthCompare = kDepthCompare;
        material::registerPass(pass);
        pass.name = kUnlitPass;  // M6.7: the same without the local lights
        material::registerPass(pass);
        pass.name = kCutoutDepthPass;
        pass.colourWrites = false;
        pass.targets[kMotionTarget] = material::TargetUse::none;
        material::registerPass(pass);
        pass.name = kCutoutShadePass;
        pass.colourWrites = true;
        pass.targets[kMotionTarget] = material::TargetUse::plain;
        pass.depthWrites = false;
        pass.depthCompare = gfx::CompareOp::equal;
        material::registerPass(pass);
        pass.name = kCutoutShadeUnlitPass;
        material::registerPass(pass);
        // The water pass (M5.11): depth tested and read in place, not written; dual-source blending,
        // the scene multiplied by the second output (the transmittance) under the first. Its pass
        // binds the colour alone (M6.4: shadeWater).
        pass.name = kWaterPass;
        pass.colourCount = 1;
        pass.targets[kMotionTarget] = pass.targets[kMaskTarget] = material::TargetUse::shaded;
        pass.depthCompare = kDepthCompare;
        pass.ownBlend = true;
        pass.blend.enable = true;
        pass.blend.srcColour = gfx::BlendFactor::one;
        pass.blend.dstColour = gfx::BlendFactor::src1Colour;
        pass.blend.srcAlpha = gfx::BlendFactor::zero;
        pass.blend.dstAlpha = gfx::BlendFactor::one;
        material::registerPass(pass);
        // The water's depth, with its motion and its share of the mask (M6.4), the colour not written.
        pass.name = kWaterDepthPass;
        pass.colourCount = kTargetCount;
        pass.colourWrites = false;
        pass.targets[kMotionTarget] = pass.targets[kMaskTarget] = material::TargetUse::plain;
        pass.depthWrites = true;
        pass.ownBlend = false;
        pass.blend = gfx::BlendState();
        material::registerPass(pass);
        // The depth views (M6.5): a depth target alone.
        material::PassDesc depthView;
        depthView.name = kDepthViewPass;
        depthView.depthFormat = kDepthViewFormat;
        depthView.depthCompare = kDepthCompare;
        depthView.depthBiasSlope = depthViewBiasSlope();
        depthView.depthBiasClamp = kDepthViewBiasClamp;
        material::registerPass(depthView);
        // The local views (M6.7): the same, into the lights' atlases.
        depthView.name = kLocalDepthPass;
        depthView.depthBiasClamp = kLocalDepthBiasClamp;
        material::registerPass(depthView);
    }
    coverage::prepare();
    impostor::prepare();
    material::prepare();
    light::prepare();
    spheres::prepare();
    gpuscene::prepare();
    froxel::prepare();
    decal::prepare();
    particle::prepare();
    particletest::prepare();
    water::prepare();
    heightfield::prepare();
    ground::prepare();
    overlay::prepare();
    compose::prepare();
    sky::prepare();
    lights::prepare();
    glare::prepare();
}

float ev100()
{
    return state().ev100;
}

void setEv100(float ev100)
{
    state().ev100 = ev100;
}

const LightReach& lightReach()
{
    return state().lightReach;
}

float depthViewBiasSlope()
{
    static const float slope = [] {
        const char* v = std::getenv("BF2_REND_VK_SHADOW_BIAS");
        return v ? -std::fabs(static_cast<float>(std::atof(v))) : -1.5f;
    }();
    return slope;
}

void addCpuTime(const char* name, double ms)
{
    if (gfx::Device* const device = bridge::device())
        device->addCpuTime(name, ms);
}

void release()
{
    spheres::release();
    particletest::release();
    particle::release();
    water::release();
    scatter::release();
    impostor::release();
    gpuscene::release();
    decal::release();
    glare::release();
    froxel::release();
    overlay::release();
    ground::release();
    heightfield::release();
    compose::release();
    coverage::release();
    material::release();
    light::release();
    State& s = state();
    gfx::Device* const device = bridge::device();
    aa::release();
    post::release();
    depthview::release();
    shadow::release();
    lights::release();
    if (device)
    {
        device->destroy(s.colour);
        device->destroy(s.motion);
        device->destroy(s.mask);
        device->destroy(s.depth);
        device->destroy(s.overlayDepth);
    }
    s.colour = gfx::Texture();
    s.motion = gfx::Texture();
    s.mask = gfx::Texture();
    s.depth = gfx::Texture();
    s.drawn = false;
    s.overlayFrame = 0;
    s.overlayDepth = gfx::Texture();
    s.previous.valid = false;
    s.width = s.height = 0;
}

} // namespace scene
} // namespace rendvk
