// rend-rewrite: what the D3D9-off stand-in offers the renderer image's draw halves.
//
// The stand-in keeps the renderer's remaining D3D9 resources on the renderer's graphics device
// (rendvk::device, Screen/Screen.h, since M6.14); its passes take their turn with the 2D helper's
// through screen::holdPass (M6.15). No D3D type appears in this header, so renderer code can include
// it beside the engine's own headers; the functions are defined in D3D9Off.cpp (bf2_rendvk_forward).
// Design: docs/rend-rewrite/ (M1.2, M1.3, M6.14, M6.15).
#ifndef RENDVK_D3D9OFF_BRIDGE_H
#define RENDVK_D3D9OFF_BRIDGE_H

#include "../Gfx/Device.h"
#include "../Screen/Screen.h"

namespace rendvk {
namespace bridge {

// Ends the stand-in's part of the frame, before the renderer presents it: ends the open pass,
// uploads the textures changed since their last upload, and counts the frame for the census
// (Census.h). Does nothing while no D3D9 device exists.
void endFrame();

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
