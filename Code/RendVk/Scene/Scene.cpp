// rend-rewrite M2.3, M2.8, M2.9, M3.4: the 3D scene's frame; see Scene.h.
#include "Scene.h"

#include "../D3D9Off/Bridge.h"
#include "../Light/Light.h"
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
#include "../Sky/Sky.h"
#include "ParticleTest.h"
#include "Spheres.h"

#include <algorithm>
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
    light::gpu::LightFrame light;
    wind::gpu::WindState wind;
    wind::gpu::WindState previousWind;
    froxel::gpu::FroxelGrid froxel;
    decal::gpu::DecalFrame decals;
    particle::gpu::ParticleFrame particles;
    water::gpu::WaterFrame water;
};
static_assert(sizeof(FrameConstants) == 560, "FrameConstants matches frame.slang");

// Shaders/scene.slang, Push.
struct Push
{
    uint32_t scene;
    uint32_t frameBuffer;
    uint32_t frameOffset;
    float height;
};

// The scene's clear colour (a display value, scaled when the scene begins): what shows where nothing is drawn, the sky dome included
// (a map without one, or a frame before it loads).
const gfx::Colour kClearColour{0.10f, 0.13f, 0.18f, 1.0f};

struct State
{
    gfx::Texture colour;
    gfx::Texture depth;
    gfx::Texture overlayDepth;  // the overlay's own (M5.9), so the world's depth outlives the frame
    uint32_t width = 0;
    uint32_t height = 0;
    gfx::Pipeline tonemap;
    gfx::Pipeline grid;
    bool gridOn = false;
    float gridHeight = 0.0f;
    bool open = false;  // begin() opened the scene pass this frame
    bool depthReadOnly = false;  // readDepth() opened it again with its depth read-only (M5.9)
    FrameRef frame;
    View view;
    float viewProjection[4][4];  // the frame's, as the frame constants hold it
    particle::gpu::ParticleFrame particles{};  // the frame's, for the overlay's constants
    water::gpu::WaterFrame water{};            // likewise (M5.11)
    PreviousDepth previous;      // what the depth target holds from the last frame (M5.9)
    light::gpu::LightFrame light{};
    wind::gpu::WindState wind{};          // this frame's (M5.4), for the overlay's constants
    wind::gpu::WindState previousWind{};
    float ev100 = 15.0f;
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
    if (s.tonemap)
        return true;

    gfx::PipelineDesc tonemap;
    tonemap.name = "scene tonemap";
    tonemap.module = "scene";
    tonemap.vertexEntry = "fullscreenVs";
    tonemap.fragmentEntry = "tonemapPs";
    tonemap.colourCount = 1;
    tonemap.colourFormats[0] = device->swapchainFormat();
    s.tonemap = device->createPipeline(tonemap);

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
        pd.colourCount = 1;
        pd.colourFormats[0] = kColourFormat;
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
    if (s.colour && s.depth && s.overlayDepth && s.width == width && s.height == height)
        return true;
    device.destroy(s.colour);
    device.destroy(s.depth);
    device.destroy(s.overlayDepth);
    s.colour = gfx::Texture();
    s.depth = gfx::Texture();
    s.overlayDepth = gfx::Texture();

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
    s.colour = device.createTexture(colour);
    s.depth = device.createTexture(depth);
    s.overlayDepth = device.createTexture(overlayDepth);
    if (!s.colour || !s.depth || !s.overlayDepth)
        return false;  // logged by the graphics layer
    s.width = width;
    s.height = height;
    std::fprintf(stderr, "[rend-vk] scene: targets %ux%u (RGBA16F colour, D32F reverse-Z depth)\n", width, height);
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
    s.depthReadOnly = false;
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
    FrameConstants f;
    writeCamera(f, view, width, height);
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
    lf.exposure = {exposure, 1.0f / exposure, l.environmentIntensity, 0.0f};
    light::describe(lf);
    s.light = lf;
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
    {
        const CpuTimer cullTimer("gpu scene cull");
        gpuscene::cull(*cmd);
    }
    // The decals placed with the scene's transforms and binned into the grid (M5.8).
    {
        const CpuTimer decalTimer("decals");
        decal::update(*cmd, view, s.frame, f.froxel);
    }
    // The heightfield's work after a load (its normals, M4.2), outside the pass too.
    heightfield::update(*cmd);
    // The ground's quadtree after a load, and the main view's node list (M4.4).
    {
        const CpuTimer groundTimer("ground select");
        ground::update(*cmd, view);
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

    gfx::PassDesc pass;
    pass.name = "scene";
    pass.colourCount = 1;
    pass.colour[0].texture = s.colour;
    pass.colour[0].load = gfx::LoadOp::clear;
    const float clearScale = displayScale > 0.0f ? displayScale : 1.0f;
    pass.colour[0].clear = gfx::Colour{kClearColour.r * clearScale, kClearColour.g * clearScale,
                                       kClearColour.b * clearScale, 1.0f};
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
    f.light = s.light;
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
    std::memcpy(constants.data, &f, sizeof(f));
    out.buffer = device->descriptor(constants.buffer);
    out.offset = static_cast<uint32_t>(constants.offset);
    // Since M5.9 the overlay draws over a depth of its own, cleared to the far plane (reverse-Z), in a
    // pass of its own: the world's depth stays as the world left it.
    cmd->endPass();
    s.depthReadOnly = false;
    gfx::PassDesc pass;
    pass.name = "scene overlay";
    pass.colourCount = 1;
    pass.colour[0].texture = s.colour;
    pass.colour[0].load = gfx::LoadOp::load;
    pass.depth.texture = s.overlayDepth;
    pass.depth.depthLoad = gfx::LoadOp::clear;
    pass.depth.clearDepth = 0.0f;
    if (!cmd->beginPass(pass))
    {
        cmd->endPass();  // logged by the graphics layer
        s.open = false;
        return false;
    }
    return true;
}

bool readDepth()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gfx::CommandList* const cmd = s.open && device ? device->beginFrame() : nullptr;
    if (!cmd)
        return false;
    if (s.depthReadOnly)
        return true;
    cmd->endPass();
    gfx::PassDesc pass;
    pass.name = "scene blended";
    pass.colourCount = 1;
    pass.colour[0].texture = s.colour;
    pass.colour[0].load = gfx::LoadOp::load;
    pass.depth.texture = s.depth;
    pass.depth.depthLoad = gfx::LoadOp::load;
    pass.depth.stencilLoad = gfx::LoadOp::load;
    pass.depth.readOnly = true;
    if (!cmd->beginPass(pass))
    {
        cmd->endPass();  // logged by the graphics layer
        s.open = false;
        return false;
    }
    s.depthReadOnly = true;
    return true;
}

bool writeDepth()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    gfx::CommandList* const cmd = s.open && device ? device->beginFrame() : nullptr;
    if (!cmd)
        return false;
    if (!s.depthReadOnly)
        return true;
    cmd->endPass();
    s.depthReadOnly = false;
    gfx::PassDesc pass;
    pass.name = "scene water depth";
    pass.colourCount = 1;
    pass.colour[0].texture = s.colour;
    pass.colour[0].load = gfx::LoadOp::load;
    pass.depth.texture = s.depth;
    pass.depth.depthLoad = gfx::LoadOp::load;
    pass.depth.stencilLoad = gfx::LoadOp::load;
    if (!cmd->beginPass(pass))
    {
        cmd->endPass();  // logged by the graphics layer
        s.open = false;
        return false;
    }
    return true;
}

const PreviousDepth& previousDepth()
{
    return state().previous;
}

const light::gpu::LightFrame& light()
{
    return state().light;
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
    s.depthReadOnly = false;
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

    gfx::PassDesc pass;
    pass.name = "tonemap";
    pass.colourCount = 1;
    pass.colour[0].swapchain = true;
    pass.colour[0].load = gfx::LoadOp::discard;
    if (!cmd->beginPass(pass))
    {
        cmd->endPass();  // the window has no area, or logged by the graphics layer
        return;
    }
    Push push{device->descriptor(s.colour), 0, 0, 0.0f};
    cmd->setPipeline(s.tonemap);
    cmd->pushConstants(&push, sizeof(push));
    cmd->draw(3);
    cmd->endPass();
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
    // The scene pass of material pipelines (Material/Material.h), registered before they are made.
    {
        material::PassDesc pass;
        pass.name = kMaterialPass;
        pass.colourCount = 1;
        pass.colourFormats[0] = kColourFormat;
        pass.depthFormat = kDepthFormat;
        pass.depthCompare = kDepthCompare;
        material::registerPass(pass);
        pass.name = kCutoutDepthPass;
        pass.colourWrites = false;
        material::registerPass(pass);
        pass.name = kCutoutShadePass;
        pass.colourWrites = true;
        pass.depthWrites = false;
        pass.depthCompare = gfx::CompareOp::equal;
        material::registerPass(pass);
        // The water pass (M5.11): depth tested and read in place, not written; dual-source blending,
        // the scene multiplied by the second output (the transmittance) under the first.
        pass.name = kWaterPass;
        pass.depthCompare = kDepthCompare;
        pass.ownBlend = true;
        pass.blend.enable = true;
        pass.blend.srcColour = gfx::BlendFactor::one;
        pass.blend.dstColour = gfx::BlendFactor::src1Colour;
        pass.blend.srcAlpha = gfx::BlendFactor::zero;
        pass.blend.dstAlpha = gfx::BlendFactor::one;
        material::registerPass(pass);
        pass.name = kWaterDepthPass;
        pass.colourWrites = false;
        pass.depthWrites = true;
        pass.ownBlend = false;
        pass.blend = gfx::BlendState();
        material::registerPass(pass);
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
    if (device)
    {
        device->destroy(s.colour);
        device->destroy(s.depth);
        device->destroy(s.overlayDepth);
    }
    s.colour = gfx::Texture();
    s.depth = gfx::Texture();
    s.overlayDepth = gfx::Texture();
    s.previous.valid = false;
    s.width = s.height = 0;
}

} // namespace scene
} // namespace rendvk
