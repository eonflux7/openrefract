// rend-rewrite: the GPU format of a D3D9 texture format, shared by the D3D9 stand-in's texture
// bridge (D3D9Off.cpp) and the renderer's own texture loads (Texture/TextureManagerLoad.inc).
//
// D3D9 formats are given as their numeric D3DFORMAT values, so this header needs no D3D headers.
// Design: docs/rend-rewrite/ (M1.3, M2.5).
#ifndef RENDVK_TEXTURE_FORMATS_H
#define RENDVK_TEXTURE_FORMATS_H

#include "../Gfx/Resources.h"

#include <cstdint>

namespace rendvk {
namespace texture {

// D3DFORMAT values used here and by the DDS reader (Texture.cpp).
enum D3DFormat : uint32_t
{
    d3dR8G8B8 = 20,
    d3dA8R8G8B8 = 21,
    d3dX8R8G8B8 = 22,
    d3dR5G6B5 = 23,
    d3dX1R5G5B5 = 24,
    d3dA1R5G5B5 = 25,
    d3dA4R4G4B4 = 26,
    d3dA8 = 28,
    d3dX4R4G4B4 = 30,
    d3dA2B10G10R10 = 31,
    d3dA8B8G8R8 = 32,
    d3dX8B8G8R8 = 33,
    d3dG16R16 = 34,
    d3dL8 = 50,
    d3dA8L8 = 51,
    d3dL16 = 81,
    d3dR16F = 111,
    d3dG16R16F = 112,
    d3dA16B16G16R16F = 113,
    d3dR32F = 114,
    d3dG32R32F = 115,
    d3dA32B32G32R32F = 116,
    d3dDXT1 = 0x31545844u,  // MAKEFOURCC('D', 'X', 'T', '1')
    d3dDXT2 = 0x32545844u,
    d3dDXT3 = 0x33545844u,
    d3dDXT4 = 0x34545844u,
    d3dDXT5 = 0x35545844u,
    d3dATI1 = 0x31495441u,  // MAKEFOURCC('A', 'T', 'I', '1')
};

// The GPU format a texture of D3D9 format `d3dFormat` is stored in, and the swizzle that makes it
// read as D3D9 reads that format: opaque alpha for the formats without alpha, luminance and alpha
// for L8, A8 and A8L8, the component order of A4R4G4B4. False for formats with no GPU format.
inline bool gpuFormat(uint32_t d3dFormat, gfx::Format& out, gfx::Swizzle& swizzle)
{
    using C = gfx::Component;
    swizzle = gfx::Swizzle();
    const gfx::Swizzle opaque{C::identity, C::identity, C::identity, C::one};
    switch (d3dFormat)
    {
    case d3dA8R8G8B8: out = gfx::Format::bgra8Unorm; return true;
    case d3dX8R8G8B8: out = gfx::Format::bgra8Unorm; swizzle = opaque; return true;
    case d3dA8B8G8R8: out = gfx::Format::rgba8Unorm; return true;
    case d3dX8B8G8R8: out = gfx::Format::rgba8Unorm; swizzle = opaque; return true;
    case d3dR5G6B5: out = gfx::Format::r5g6b5Unorm; return true;
    case d3dA1R5G5B5: out = gfx::Format::a1r5g5b5Unorm; return true;
    case d3dX1R5G5B5: out = gfx::Format::a1r5g5b5Unorm; swizzle = opaque; return true;
    // Bits 15-12 alpha, 11-8 red, 7-4 green, 3-0 blue, which B4G4R4A4 names blue, green, red, alpha.
    case d3dA4R4G4B4: out = gfx::Format::b4g4r4a4Unorm; swizzle = {C::g, C::r, C::a, C::b}; return true;
    case d3dX4R4G4B4: out = gfx::Format::b4g4r4a4Unorm; swizzle = {C::g, C::r, C::a, C::one}; return true;
    case d3dA2B10G10R10: out = gfx::Format::rgb10a2Unorm; return true;
    case d3dL8: out = gfx::Format::r8Unorm; swizzle = {C::r, C::r, C::r, C::one}; return true;
    case d3dA8: out = gfx::Format::r8Unorm; swizzle = {C::zero, C::zero, C::zero, C::r}; return true;
    // Luminance in the low byte, alpha in the high one.
    case d3dA8L8: out = gfx::Format::rg8Unorm; swizzle = {C::r, C::r, C::r, C::g}; return true;
    case d3dDXT1: out = gfx::Format::bc1Unorm; return true;
    case d3dDXT2: case d3dDXT3: out = gfx::Format::bc2Unorm; return true;
    case d3dDXT4: case d3dDXT5: out = gfx::Format::bc3Unorm; return true;
    case d3dATI1: out = gfx::Format::bc4Unorm; return true;
    case d3dR16F: out = gfx::Format::r16Float; return true;
    case d3dG16R16F: out = gfx::Format::rg16Float; return true;
    case d3dA16B16G16R16F: out = gfx::Format::rgba16Float; return true;
    case d3dR32F: out = gfx::Format::r32Float; return true;
    case d3dG32R32F: out = gfx::Format::rg32Float; return true;
    case d3dA32B32G32R32F: out = gfx::Format::rgba32Float; return true;
    default: return false;
    }
}

} // namespace texture
} // namespace rendvk

#endif // RENDVK_TEXTURE_FORMATS_H
