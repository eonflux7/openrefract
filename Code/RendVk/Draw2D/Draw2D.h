// rend-rewrite M1.4: the 2D draw helper for the draw halves of the menu and HUD (Swiff, the fonts,
// the movies, the loading screen, the console overlay, QuadDrawer, the name tags).
//
// A draw half describes a draw with vertices in D3D9 clip space and records it here. Each draw
// carries its own blend, cull, alpha test and depth test; the clip - the viewport, the scissor and
// Swiff's stencil masks - stays set between draws, as the D3D9 state it replaces did, and is set by
// the retail layer where retail set that state (M6.15, decision 10), so the fonts Swiff flushes keep
// Swiff's clip. The helper draws into the back buffer and the screen's depth target, in a pass it
// keeps open across draws (screen::holdPass), with the vertices copied into the frame's transient
// memory, at D3D9's pixel centres. Shaders/ui.slang is the shader. Since M6.3 a draw can sample a
// second texture (the HUD's masked quads, the name tags' bars and icons). Design: docs/rend-rewrite/.
#ifndef RENDVK_DRAW2D_DRAW2D_H
#define RENDVK_DRAW2D_DRAW2D_H

#include "../Gfx/Commands.h"
#include "../Gfx/Resources.h"

#include <cstddef>
#include <cstdint>

namespace rendvk {
namespace draw2d {

// The vertex format: a position (x and y in D3D9 clip space, y up; z feeds kSelector or kDepth), a
// D3DCOLOR (0xAARRGGBB) and texture coordinates. The same layout as the font renderer's vertices.
struct Vertex
{
    float x, y, z;
    uint32_t colour;
    float u, v;
};
static_assert(sizeof(Vertex) == 24, "Vertex is the 24-byte font vertex");

// A vertex with the second texture's coordinates (u2, v2), for draws with a second layer (M6.3).
struct LayeredVertex
{
    float x, y, z;
    uint32_t colour;
    float u, v;
    float u2, v2;
};
static_assert(sizeof(LayeredVertex) == 32, "LayeredVertex is Vertex and two floats");

// Draw::flags.
enum : uint32_t
{
    kVertexColour = 1,  // the colour comes from the vertices; without it, from Draw::colour
    kTexture = 2,       // the colour is multiplied by Draw::texture
    kTexGen = 4,        // texture coordinates from texGenS/T and the position, not the vertices
    kSelector = 8,      // with kTexture, Swiff's mix: the position's z (0 or 1) selects the textured
                        // colour or the flat one; alpha is always texture times colour
    kDepth = 16,        // the position's z goes through the transform (it is 0 without), for draws
                        // whose depth is tested or clipped; not with kSelector
};

// How a second texture (Draw::layer2, with kTexture) joins the first, sampled with the same sampler
// at the vertices' u2, v2. Not with kTexGen.
enum class Layer2 : uint32_t
{
    none,
    maskAlpha,  // the result's alpha is multiplied by the second texture's alpha
    lerp,       // the texture is lerp(first, second, layer2Mix), then multiplied by the colour
    threshold,  // the second texture where layer2Mix < u (clamped to 0..1), else the first
};

// The blending of the usual 2D draws: source alpha over the target (D3D9's SRCALPHA, INVSRCALPHA).
gfx::BlendState alphaBlend();

struct Draw
{
    const char* name = "";  // the draw half, for logs: swiff, font, movie, quad, nametag, ...
    gfx::Topology topology = gfx::Topology::triangleList;
    const Vertex* vertices = nullptr;
    const LayeredVertex* layeredVertices = nullptr;  // in place of vertices, for a second layer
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
    // The second texture, named as the first is (a null one samples as opaque black), and how it
    // joins the first.
    Layer2 layer2 = Layer2::none;
    float layer2Mix = 0.0f;
    gfx::Texture gpuTexture2;
    const void* texture2 = nullptr;

    // The draw's own state. The colour writes are the clip's (off while a stencil mask is drawn),
    // not the blend's.
    gfx::BlendState blend;                     // off: the colour replaces the target's
    gfx::CullMode cull = gfx::CullMode::none;  // D3D9's: clockwise is front
    bool alphaTest = false;                    // alpha * 255 compared with alphaRef, as D3D9's test
    gfx::CompareOp alphaCompare = gfx::CompareOp::always;
    uint8_t alphaRef = 0;
    bool depthTest = false;                    // against the screen's depth target (D3D9's
    bool depthWrite = false;                   // ZENABLE: off, it writes no depth either)
    gfx::CompareOp depthCompare = gfx::CompareOp::lessEqual;
};

// A draw half's vertex or index buffer in CPU memory, in place of a buffer manager's buffer
// (M6.15): `count` elements of `stride` bytes, zeroed, kept across frames as a D3D9 buffer keeps its
// contents. A draw copies what it reads into the frame's memory.
class CpuBuffer
{
public:
    CpuBuffer(uint32_t count, uint32_t stride)
        : m_count(count), m_stride(stride), m_bytes(new uint8_t[size_t(count) * stride]())
    {
    }
    ~CpuBuffer() { delete[] m_bytes; }
    CpuBuffer(const CpuBuffer&) = delete;
    CpuBuffer& operator=(const CpuBuffer&) = delete;

    // The elements from `first` on (a lock's pointer); null past the end.
    void* at(uint32_t first) { return first < m_count ? m_bytes + size_t(first) * m_stride : nullptr; }
    uint32_t count() const { return m_count; }
    uint32_t stride() const { return m_stride; }

private:
    uint32_t m_count;
    uint32_t m_stride;
    uint8_t* m_bytes;
};

// The D3DCOLOR (0xAARRGGBB) of a colour given as floats, each clamped to 0..1 and rounded.
uint32_t packColour(float r, float g, float b, float a);

// Records the draw into the frame. Returns false if nothing was recorded: an empty draw, no frame,
// a topology the helper does not draw, a second layer with kTexGen or without kTexture (logged
// once), or no pipeline or memory (logged).
bool draw(const Draw& draw);

// ------------------------------------------------------------------------------------- the clip

// Swiff's stencil masks: a mask shape is drawn into the stencil, writing the reference (with the
// colour writes off, setColourWrites), then draws land only where the stencil holds it.
enum class Stencil : uint8_t
{
    off,
    writeMask,   // the stencil test always passes and the reference replaces the stencil
    insideMask,  // draws pass where the stencil equals the reference
};

// The viewport, in pixels of the back buffer; positions map to it as D3D9 maps them (the clip
// space's -1..1 to its edges). Until set, and after resetClip, the whole back buffer.
void setViewport(int32_t x, int32_t y, uint32_t width, uint32_t height);
// The viewport set now (the whole back buffer if none is).
void viewport(int32_t& x, int32_t& y, uint32_t& width, uint32_t& height);

// Draws land only inside `rect` (pixels of the back buffer) until setScissor(nullptr).
void setScissor(const gfx::Rect* rect);

void setStencil(Stencil stencil, uint8_t ref);

// Whether draws write colour (D3D9's COLORWRITEENABLE all or none); on until set.
void setColourWrites(bool on);

// The stencil mask and colour writes set now, to put back later (Swiff's display brackets them, as
// the state manager's push and pop did).
struct Masking
{
    Stencil stencil = Stencil::off;
    uint8_t ref = 0;
    bool colourWrites = true;
};
Masking masking();
void setMasking(const Masking& masking);

// The whole back buffer, no scissor, no stencil mask: the clip a frame starts with.
void resetClip();

// Fills `count` rectangles of the back buffer (pixels, cut to the viewport, as D3D9's Clear cuts
// them) with `colour` (gamma space, as the swapchain holds it); depth and stencil are left alone.
void clear(const gfx::Rect* rects, uint32_t count, const gfx::Colour& colour);

// Makes the pipelines the menu draws with (alpha blending; no stencil, a stencil mask and drawing
// inside one; triangle lists and strips and line strips), so the first menu frames do not make
// them. Call once the screen is open; later calls do nothing. Pipelines another state needs are made
// at its first draw and logged by the graphics layer.
void prepare();

} // namespace draw2d
} // namespace rendvk

#endif // RENDVK_DRAW2D_DRAW2D_H
