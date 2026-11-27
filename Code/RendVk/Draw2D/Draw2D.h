// rend-rewrite M1.4: the 2D draw helper for the draw halves of the menu and HUD (Swiff, fonts).
//
// A draw half describes a draw with vertices in D3D9 clip space and records it here instead of
// calling DrawPrimitive. The helper copies the vertices into the frame's transient memory and draws
// them into the D3D9 render target and depth surface bound now, with the D3D9 blend, colour-write,
// stencil, cull, alpha-test, viewport and scissor states (bridge::pass), at D3D9's pixel centres.
// Shaders/ui.slang is the shader. No D3D type appears here; textures are named by the renderer's
// D3D9 texture pointer and reach the GPU through the texture bridge. Design: docs/rend-rewrite/.
#ifndef RENDVK_DRAW2D_DRAW2D_H
#define RENDVK_DRAW2D_DRAW2D_H

#include "../Gfx/Commands.h"
#include "../Gfx/Resources.h"

#include <cstdint>

namespace rendvk {
namespace draw2d {

// The one vertex format: a position (x and y in D3D9 clip space, y up; z only feeds kSelector), a
// D3DCOLOR (0xAARRGGBB) and texture coordinates. The same layout as the font renderer's vertices.
struct Vertex
{
    float x, y, z;
    uint32_t colour;
    float u, v;
};
static_assert(sizeof(Vertex) == 24, "Vertex is the 24-byte font vertex");

// Draw::flags.
enum : uint32_t
{
    kVertexColour = 1,  // the colour comes from the vertices; without it, from Draw::colour
    kTexture = 2,       // the colour is multiplied by Draw::texture
    kTexGen = 4,        // texture coordinates from texGenS/T and the position, not the vertices
    kSelector = 8,      // with kTexture, Swiff's mix: the position's z (0 or 1) selects the textured
                        // colour or the flat one; alpha is always texture times colour
};

struct Draw
{
    gfx::Topology topology = gfx::Topology::triangleList;
    const Vertex* vertices = nullptr;
    uint32_t vertexCount = 0;
    uint32_t flags = kVertexColour;
    float colour[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // RGBA, clamped to 0..1 as D3D9 shader colours are
    // A D3D9 matrix (row vector times matrix, 16 floats row by row) the position is multiplied
    // by, or null to use the position as it is.
    const float* transform = nullptr;
    float texGenS[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // with kTexGen: u = x * S[0] + y * S[1] + S[3]
    float texGenT[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    // With kTexture: the GPU texture to sample (a file load's, texture::of in Texture/Texture.h),
    // or when that is null the renderer's IDirect3DBaseTexture9 of a 2D texture, through the
    // bridge. Neither, or a D3D9 texture without a GPU copy, samples as opaque black, as D3D9
    // samples an unbound texture.
    gfx::Texture gpuTexture;
    const void* texture = nullptr;
    gfx::SamplerDesc sampler;
};

// Records the draw into the frame. Returns false if nothing was recorded: an empty draw, no pass
// (the bridge logs why), a topology the helper does not draw, or no pipeline or memory (logged).
bool draw(const Draw& draw);

// Makes the pipelines the menu draws with (alpha blending; no stencil, a stencil mask and drawing
// inside one; triangle lists and strips and line strips; with and without the automatic depth
// surface), so the first menu frames do not make them. Call once the D3D9 device exists; later
// calls do nothing. Pipelines another state needs are made at its first draw and logged by the
// graphics layer.
void prepare();

} // namespace draw2d
} // namespace rendvk

#endif // RENDVK_DRAW2D_DRAW2D_H
