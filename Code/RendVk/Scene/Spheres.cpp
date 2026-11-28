// rend-rewrite M3.4: the material spheres; see Spheres.h.
#include "Spheres.h"

#include "../D3D9Off/Bridge.h"
#include "../Material/Material.h"
#include "../Material/Standard.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rendvk {
namespace scene {
namespace spheres {

namespace {

constexpr int kColumns = 6;
constexpr int kRows = 2;
constexpr uint32_t kVertices = 48 * 24 * 6;  // spheres.slang, kSegments * kRings * 6

// Shaders/spheres.slang, Push and Sphere.
struct Push
{
    uint32_t frameBuffer, frameOffset, materialBuffer, tableBuffer, tableOffset, pad[3];
};
struct Sphere
{
    float centre[4];
    uint32_t material[4];
};
static_assert(sizeof(Sphere) == 32, "Sphere matches spheres.slang");

struct State
{
    bool on = false;
    gfx::Pipeline pipeline;
    material::Instance instances[kRows][kColumns];
};

State& state()
{
    static State s;
    return s;
}

} // namespace

void prepare()
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    const char* env = std::getenv("BF2_REND_VK_SPHERES");
    if (s.on || !device || !env || std::atoi(env) == 0)
        return;
    gfx::PipelineDesc pd;
    pd.name = "material spheres";
    pd.module = "spheres";
    pd.colourCount = 1;
    pd.colourFormats[0] = kColourFormat;
    pd.depthFormat = kDepthFormat;
    pd.depthStencil.depthTest = true;
    pd.depthStencil.depthWrite = true;
    pd.depthStencil.depthCompare = kDepthCompare;
    s.pipeline = device->createPipeline(pd);
    // Linear base colours: a white dielectric (sRGB 0.8) and gold.
    const float colours[kRows][3] = {{0.604f, 0.604f, 0.604f}, {1.0f, 0.766f, 0.336f}};
    for (int row = 0; row < kRows; ++row)
        for (int column = 0; column < kColumns; ++column)
        {
            material::standard::Desc d;
            d.name = "material sphere";
            std::memcpy(d.baseColourFactor, colours[row], sizeof(colours[row]));
            d.roughness[0] = d.roughness[1] = float(column) / float(kColumns - 1);
            d.metalness = row == 1 ? 1.0f : 0.0f;
            s.instances[row][column] = material::standard::create(d);
        }
    s.on = static_cast<bool>(s.pipeline);
    std::fprintf(stderr, "[rend-vk] scene: material spheres %s (BF2_REND_VK_SPHERES)\n", s.on ? "on" : "could not be made");
    std::fflush(stderr);
}

void draw(gfx::CommandList& cmd, const View& view, FrameRef frame)
{
    State& s = state();
    gfx::Device* const device = bridge::device();
    if (!s.on || !device)
        return;
    const gfx::TransientAllocation table = device->transient(sizeof(Sphere) * kRows * kColumns, 256);
    if (!table)
        return;
    // The camera's axes in world space: the columns of the world-to-view rotation.
    const float* m = view.worldToView;
    const float right[3] = {m[0], m[4], m[8]};
    const float up[3] = {m[1], m[5], m[9]};
    const float forward[3] = {m[2], m[6], m[10]};
    Sphere* spheres = static_cast<Sphere*>(table.data);
    for (int row = 0; row < kRows; ++row)
        for (int column = 0; column < kColumns; ++column)
        {
            Sphere& sp = spheres[row * kColumns + column];
            const float x = (float(column) - 0.5f * float(kColumns - 1)) * 0.9f;
            const float y = row == 0 ? 0.45f : -0.45f;
            for (int i = 0; i < 3; ++i)
                sp.centre[i] = view.position[i] + forward[i] * 5.0f + right[i] * x + up[i] * y;
            sp.centre[3] = 0.4f;
            sp.material[0] = material::address(s.instances[row][column]);
            sp.material[1] = sp.material[2] = sp.material[3] = 0;
        }
    const Push push{frame.buffer, frame.offset, material::buffer(), device->descriptor(table.buffer),
                    static_cast<uint32_t>(table.offset), {0, 0, 0}};
    cmd.setPipeline(s.pipeline);
    cmd.pushConstants(&push, sizeof(push));
    cmd.draw(kVertices, kRows * kColumns);
}

void release()
{
    State& s = state();
    for (auto& row : s.instances)
        for (material::Instance& i : row)
            material::destroy(i);
    s = State();
}

} // namespace spheres
} // namespace scene
} // namespace rendvk
