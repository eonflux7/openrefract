// rend-rewrite: what the D3D9-off stand-in offers the renderer image's draw halves.
//
// The stand-in owns the graphics device and knows which D3D9 render target and depth surface the
// renderer has bound. A draw half keeps binding targets and setting the viewport through D3D9 (that
// is state, not drawing) and records its draws into the command list it gets here. No D3D type
// appears in this header, so renderer code can include it beside the engine's own headers; the
// functions are defined in D3D9Off.cpp (bf2_rendvk_forward). Design: docs/rend-rewrite/ (M1.2).
#ifndef RENDVK_D3D9OFF_BRIDGE_H
#define RENDVK_D3D9OFF_BRIDGE_H

#include "../Gfx/Device.h"

namespace rendvk {
namespace bridge {

// The graphics device, or null while no D3D9 device exists.
gfx::Device* device();

// The frame's command list with a pass open on the D3D9 render target 0 and depth surface bound
// now, started if needed, with the viewport and scissor (if the scissor test is on) taken from the
// D3D9 state. The pass stays open across calls until the targets change, a copy needs them, or
// the frame ends at EndScene or Present. Returns null, after logging why once per reason, if no
// device exists or the render target has no GPU texture. The pass can be a skipped one (the
// window has no area): draws into it are dropped by the command list.
gfx::CommandList* pass();

} // namespace bridge
} // namespace rendvk

#endif // RENDVK_D3D9OFF_BRIDGE_H
