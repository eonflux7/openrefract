// rend-rewrite: what the D3D9-off stand-in offers the renderer image's draw halves.
//
// The stand-in keeps the renderer's D3D9 resources on the renderer's graphics device (rendvk::device,
// Screen/Screen.h, since M6.14) and knows which D3D9 render target and depth surface the renderer
// has bound. A draw half keeps binding targets and setting the viewport through D3D9 (that is
// state, not drawing) and records its draws into the command list it gets here. No D3D type appears
// in this header, so renderer code can include it beside the engine's own headers; the functions
// are defined in D3D9Off.cpp (bf2_rendvk_forward). Design: docs/rend-rewrite/ (M1.2, M1.3, M6.14).
#ifndef RENDVK_D3D9OFF_BRIDGE_H
#define RENDVK_D3D9OFF_BRIDGE_H

#include "../Gfx/Device.h"
#include "../Screen/Screen.h"

namespace rendvk {
namespace bridge {

// The D3D9 render states a draw half follows, translated (M1.4), and what it needs to know about
// the open pass. States that are off are given their default values, so equal behaviour gives
// equal pipeline descriptions.
struct DrawState
{
    gfx::BlendState blend;                // blending and colour writes of render target 0
    gfx::DepthStencilState depthStencil;  // off when the pass has no depth surface
    gfx::CullMode cull = gfx::CullMode::none;
    gfx::FrontFace frontFace = gfx::FrontFace::clockwise;
    uint8_t stencilRef = 0;
    uint8_t stencilReadMask = 0xFF;
    uint8_t stencilWriteMask = 0xFF;
    gfx::Colour blendConstant{1.0f, 1.0f, 1.0f, 1.0f};
    bool alphaTest = false;               // D3DRS_ALPHATESTENABLE: alpha * 255 compared with alphaRef
    gfx::CompareOp alphaCompare = gfx::CompareOp::always;
    uint8_t alphaRef = 0;
    gfx::Format colourFormat = gfx::Format::undefined;  // the pass's targets, for pipelines
    gfx::Format depthFormat = gfx::Format::undefined;
    uint32_t viewportWidth = 0;           // the D3D9 viewport, for D3D9's pixel centres
    uint32_t viewportHeight = 0;
};

// The frame's command list with a pass open on the D3D9 render target 0 and depth surface bound
// now, started if needed, with the viewport and scissor (if the scissor test is on) taken from the
// D3D9 state; with `state`, also the D3D9 draw state. The pass stays open across calls until the
// targets change, a copy needs them, or the frame ends at EndScene or Present. Returns null, after
// logging why once per reason, if no device exists or the render target has no GPU texture. The
// pass can be a skipped one (the window has no area): draws into it are dropped by the command
// list.
gfx::CommandList* pass(DrawState* state = nullptr);

// Ends the pass that bridge::pass or a D3D9 clear left open, if any, so the caller can record passes
// of its own on the frame's command list (rendvk::device()->beginFrame(); the 3D scene, M2.3). The
// next D3D9 draw or clear opens a new pass on the targets bound then, loading what they hold.
void endPass();

// Ends the stand-in's part of the frame, before the renderer presents it: ends the open pass,
// uploads the textures changed since their last upload, and counts the frame for the census
// (Census.h). Does nothing while no D3D9 device exists.
void endFrame();

// The formats of the back buffer and of the automatic depth surface (undefined without one), for
// pipelines made before the first draw. False while no device exists.
bool backBufferFormats(gfx::Format& colour, gfx::Format& depth);

// The GPU texture behind one of the renderer's D3D9 textures (the IDirect3DBaseTexture9 pointer it
// holds), with the images changed since their last upload uploaded now. Sample it through
// device()->descriptor; its swizzle makes it read as D3D9 reads its format. Returns the null
// handle, counted and logged once, for a null pointer, while no device exists, and for textures
// without a GPU copy: system-memory and scratch textures, and formats with no GPU format yet
// (D3D9Off.cpp, gpuFormat).
gfx::Texture texture(const void* d3dTexture);

} // namespace bridge
} // namespace rendvk

#endif // RENDVK_D3D9OFF_BRIDGE_H
