// rend-rewrite M6.5: depth views; see DepthViews.h.
#include "DepthViews.h"

#include "../D3D9Off/Bridge.h"
#include "../Ground/Ground.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rendvk {
namespace depthview {

namespace {

// The test view's target side, texels.
constexpr uint32_t kTestSize = 2048;
// The test view's depth: from this far towards the sun from the camera to as far beyond it.
constexpr float kTestDepth = 1000.0f;
// The test view's side when the setting gives none.
constexpr float kTestSide = 200.0f;
// The inset: its side as a share of the swapchain's height, and its margin, pixels.
constexpr float kInsetShare = 0.45f;
constexpr float kInsetMargin = 16.0f;
// The inset's depth window: a point this far nearer the view than its centre is white.
constexpr float kInsetWindow = 200.0f;

// Shaders/depthview.slang, Push.
struct Push
{
    uint32_t depth;  // the view's target
    uint32_t width;  // its texels
    uint32_t height;
    uint32_t orthographic;
    float insetX;  // the inset's top left corner and side, pixels
    float insetY;
    float insetSide;
    float nearPlane;
    float targetWidth;  // the swapchain's size, pixels
    float targetHeight;
    float farPlane;
    float centre;  // the distance along the view of its centre
    float window;
    float texelX;  // a texel's width and height in metres (orthographic)
    float texelY;
    float zoom;  // the inset shows the view's middle 1 / zoom
    uint32_t layer;  // the view's layer (M6.6)
    uint32_t array;  // 1: an array target
    uint32_t pad[2];
};
static_assert(sizeof(Push) == 80, "Push matches depthview.slang");

struct State
{
    std::vector<ViewDesc> pending;  // set() since the last scene began
    std::vector<ViewDesc> views;    // the frame's
    float testSide = 0.0f;        // BF2_REND_VK_DEPTH_TEST; 0: off
    bool testDown = false;        // ":down": straight down instead of along the sun
    int debugView = -1;           // BF2_REND_VK_DEPTH_DEBUG; -1: off
    float debugZoom = 1.0f;
    gfx::Texture testTarget;
    gfx::Pipeline debugPipeline;
    bool settingsRead = false;
    bool testLogged = false;
};

State& state()
{
    static State s;
    return s;
}

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    std::fprintf(stderr, "[rend-vk] depth views: ");
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

void readSettings()
{
    State& s = state();
    if (s.settingsRead)
        return;
    s.settingsRead = true;
    if (const char* test = std::getenv("BF2_REND_VK_DEPTH_TEST"))
    {
        const float side = float(std::atof(test));
        s.testSide = side >= 10.0f ? side : kTestSide;
        s.testDown = std::strstr(test, ":down") != nullptr;
        logf("test view on (BF2_REND_VK_DEPTH_TEST): %s, %.0f m square around the camera, %ux%u",
             s.testDown ? "straight down" : "along the sun", s.testSide, kTestSize, kTestSize);
    }
    if (const char* debug = std::getenv("BF2_REND_VK_DEPTH_DEBUG"))
    {
        s.debugView = std::max(0, std::atoi(debug));
        if (const char* zoom = std::strchr(debug, ':'))
            s.debugZoom = std::max(1.0f, float(std::atof(zoom + 1)));
        logf("debug inset on (BF2_REND_VK_DEPTH_DEBUG): view %d, zoom %.1f", s.debugView, s.debugZoom);
    }
}

float dot3(const float* a, const float* b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

void cross3(const float* a, const float* b, float* out)
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

bool normalise3(float* v)
{
    const float length = std::sqrt(dot3(v, v));
    if (length < 1e-6f)
        return false;
    v[0] /= length;
    v[1] /= length;
    v[2] /= length;
    return true;
}

// The test view: orthographic along `sun` (the direction the light travels), `side` metres square,
// centred on the camera, from kTestDepth before it to kTestDepth beyond. False without a sun.
bool testView(const scene::View& camera, const float* sun, float side, scene::View& out)
{
    float forward[3] = {sun[0], sun[1], sun[2]};
    if (!normalise3(forward))
        return false;
    // D3D's left-handed look-at: x = up x z, y = z x x; row vectors.
    float up[3] = {0.0f, 1.0f, 0.0f};
    if (std::fabs(forward[1]) > 0.99f)
    {
        up[1] = 0.0f;
        up[2] = 1.0f;
    }
    float right[3], along[3];
    cross3(up, forward, right);
    normalise3(right);
    cross3(forward, right, along);
    const float eye[3] = {camera.position[0] - forward[0] * kTestDepth, camera.position[1] - forward[1] * kTestDepth,
                          camera.position[2] - forward[2] * kTestDepth};
    const float worldToView[16] = {right[0], along[0], forward[0], 0.0f,
                                   right[1], along[1], forward[1], 0.0f,
                                   right[2], along[2], forward[2], 0.0f,
                                   -dot3(right, eye), -dot3(along, eye), -dot3(forward, eye), 1.0f};
    // D3D's left-handed orthographic projection from the near to the far distance.
    const float nearPlane = 1.0f;
    const float farPlane = 2.0f * kTestDepth;
    const float projection[16] = {2.0f / side, 0.0f, 0.0f, 0.0f,
                                  0.0f, 2.0f / side, 0.0f, 0.0f,
                                  0.0f, 0.0f, 1.0f / (farPlane - nearPlane), 0.0f,
                                  0.0f, 0.0f, nearPlane / (nearPlane - farPlane), 1.0f};
    out = scene::makeView(worldToView, projection, eye, nearPlane, farPlane, true);
    return true;
}

} // namespace

void set(const ViewDesc* views, uint32_t count)
{
    State& s = state();
    if (count > scene::kMaxDepthViews)
    {
        static bool logged = false;
        if (!logged)
            logf("%u views set, the first %u drawn (logged once)", count, scene::kMaxDepthViews);
        logged = true;
        count = scene::kMaxDepthViews;
    }
    s.pending.assign(views, views + (views ? count : 0));
}

uint32_t count()
{
    return static_cast<uint32_t>(state().views.size());
}

const ViewDesc* views()
{
    return state().views.data();
}

void beginFrame(const scene::View& camera, const float sun[3])
{
    State& s = state();
    readSettings();
    s.views.swap(s.pending);
    s.pending.clear();
    if (s.views.empty() && s.testSide > 0.0f)
    {
        gfx::Device* const device = bridge::device();
        if (device && !s.testTarget)
        {
            gfx::TextureDesc td;
            td.format = scene::kDepthViewFormat;
            td.usage = gfx::TextureUsage::depthTarget | gfx::TextureUsage::sampled;
            td.width = td.height = kTestSize;
            td.name = "depth view test";
            s.testTarget = device->createTexture(td);  // logged by the graphics layer when it fails
        }
        ViewDesc d;
        const float down[3] = {0.0f, -1.0f, 0.0f};
        if (s.testDown)
            sun = down;
        if (s.testTarget && testView(camera, sun, s.testSide, d.scene.view))
        {
            d.scene.castersOnly = true;
            d.target = s.testTarget;
            d.name = "depth view test";
            s.views.push_back(d);
            if (!s.testLogged)
                logf("test view: direction %.2f %.2f %.2f", sun[0], sun[1], sun[2]);
            s.testLogged = true;
        }
    }
    std::vector<gpuscene::DepthView> scene;
    scene.reserve(s.views.size());
    for (const ViewDesc& d : s.views)
        scene.push_back(d.scene);
    gpuscene::setDepthViews(scene.data(), static_cast<uint32_t>(scene.size()));
}

void draw(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!device)
        return;
    for (uint32_t i = 0; i < s.views.size(); ++i)
    {
        const ViewDesc& d = s.views[i];
        gfx::TextureDesc td;
        if (!device->describe(d.target, td))
            continue;
        const scene::FrameRef frame = scene::viewFrame(d.scene.view, td.width, td.height);
        if (!frame.buffer)
            continue;
        gfx::PassDesc pass;
        pass.name = d.name;
        pass.depth.texture = d.target;
        pass.depth.layer = d.layer;
        pass.depth.depthLoad = gfx::LoadOp::clear;
        pass.depth.clearDepth = 0.0f;  // reverse-Z: the far plane
        if (!cmd.beginPass(pass))
        {
            cmd.endPass();  // logged by the graphics layer
            continue;
        }
        gpuscene::drawDepth(cmd, i, frame);
        ground::drawDepth(cmd, i, frame);
        cmd.endPass();
    }
}

void endFrame(gfx::CommandList& cmd)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (device && s.debugView >= 0 && uint32_t(s.debugView) < s.views.size() && s.debugPipeline)
    {
        const ViewDesc& d = s.views[uint32_t(s.debugView)];
        gfx::TextureDesc td;
        device->describe(d.target, td);
        uint32_t width = 0, height = 0;
        device->swapchainExtent(width, height);
        const scene::View& v = d.scene.view;
        const bool orthographic = v.projection[11] == 0.0f;
        Push push{};
        push.depth = device->descriptor(d.target);
        push.width = td.width;
        push.height = td.height;
        push.nearPlane = v.nearPlane;
        push.farPlane = v.farPlane;
        const float side = std::floor(float(height) * kInsetShare);
        push.insetX = float(width) - side - kInsetMargin;
        push.insetY = float(height) - side - kInsetMargin;
        push.insetSide = side;
        push.targetWidth = float(width);
        push.targetHeight = float(height);
        push.centre = 0.5f * (v.nearPlane + v.farPlane);
        push.window = kInsetWindow;
        push.orthographic = orthographic ? 1u : 0u;
        push.zoom = s.debugZoom;
        push.layer = d.layer;
        push.array = td.layers > 1 || td.array ? 1u : 0u;
        if (orthographic && v.projection[0] != 0.0f && v.projection[5] != 0.0f)
        {
            push.texelX = 2.0f / std::fabs(v.projection[0]) / float(td.width);
            push.texelY = 2.0f / std::fabs(v.projection[5]) / float(td.height);
        }
        gfx::PassDesc pass;
        pass.name = "depth view debug";
        pass.colourCount = 1;
        pass.colour[0].swapchain = true;
        pass.colour[0].load = gfx::LoadOp::load;
        if (cmd.beginPass(pass))
        {
            cmd.setPipeline(s.debugPipeline);
            cmd.pushConstants(&push, sizeof(push));
            cmd.draw(6);
        }
        cmd.endPass();
    }
}

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    readSettings();
    if (!device || s.debugView < 0 || s.debugPipeline)
        return;
    gfx::PipelineDesc pd;
    pd.name = "depth view debug";
    pd.module = "depthview";
    pd.vertexEntry = "insetVs";
    pd.fragmentEntry = "insetPs";
    pd.colourCount = 1;
    pd.colourFormats[0] = device->swapchainFormat();
    s.debugPipeline = device->createPipeline(pd);
}

void release()
{
    State& s = state();
    if (gfx::Device* const device = bridge::device())
        device->destroy(s.testTarget);
    s.testTarget = gfx::Texture();
    s.debugPipeline = gfx::Pipeline();
    s.views.clear();
    s.pending.clear();
}

} // namespace depthview
} // namespace rendvk
