// [TEMP] [CHOSEN, not recovered] Opt-in native client captures for issue #36.
// [RETIRE-WHEN: client-test-automation-replaced] Retain until the shared scenario
// runner supplies equivalent labelled captures and timing records.
#pragma once
#include <vector>
struct IDirect3DSwapChain9;

// Saves a pending shared input-script capture when BF2_CAPTURE_DIR is configured.
// Called before Present so discard swap chains still contain the rendered frame.
void bf2LinuxCaptureBeforePresent(IDirect3DSwapChain9* chain);

// The same for a renderer without a D3D9 swap chain (the Vulkan renderer, rend-rewrite M6.14):
// `readRgb` reads the frame drawn so far as rows of red, green and blue bytes, tightly packed,
// and returns false when it cannot.
void bf2LinuxCaptureFrame(bool (*readRgb)(std::vector<unsigned char>& rgb, unsigned& width, unsigned& height));
