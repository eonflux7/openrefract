// rend-rewrite: the GPU format of a D3D9 texture format, for the renderer's own texture loads and
// code-made textures (Texture/TextureManagerLoad.inc, TextureManagerCreate.inc) and its format
// queries (Adapter/RendererInit.cpp).
//
// D3D9 formats are given as their numeric D3DFORMAT values, so this header needs no D3D headers.
// Design: docs/subsystems/renderer/ (M1.3, M2.5).
#ifndef RENDVK_TEXTURE_FORMATS_H
#define RENDVK_TEXTURE_FORMATS_H

#include "../Gfx/Resources.h"

#include <cstddef>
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

// Whether D3D9 format `d3dFormat` has an alpha channel. One without (DXT1 among them: its 1-bit
// alpha is not used by the content) reads alpha as 1.
inline bool hasAlpha(uint32_t d3dFormat)
{
    switch (d3dFormat)
    {
    case d3dA8R8G8B8: case d3dA1R5G5B5: case d3dA4R4G4B4: case d3dA8: case d3dA2B10G10R10:
    case d3dA8B8G8R8: case d3dA8L8: case d3dA16B16G16R16F: case d3dA32B32G32R32F:
    case d3dDXT2: case d3dDXT3: case d3dDXT4: case d3dDXT5:
        return true;
    default:
        return false;
    }
}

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

// The 16-bit colour formats a file load expands to 8 bits per channel (M3.5): they have no sRGB form,
// and the material system reads colour textures through sRGB views. Such a texture is stored as
// bgra8Unorm (expand16) and packed back for a lock (pack16); its D3D9 format stays the file's.
inline bool expandsTo8(uint32_t d3dFormat)
{
    return d3dFormat == d3dR5G6B5 || d3dFormat == d3dX1R5G5B5 || d3dFormat == d3dA1R5G5B5 ||
           d3dFormat == d3dA4R4G4B4 || d3dFormat == d3dX4R4G4B4;
}

// The format and swizzle a file load stores a texture of D3D9 format `d3dFormat` in: gpuFormat's,
// or bgra8Unorm for the formats expandsTo8 names.
inline bool loadFormat(uint32_t d3dFormat, gfx::Format& out, gfx::Swizzle& swizzle)
{
    if (!expandsTo8(d3dFormat))
        return gpuFormat(d3dFormat, out, swizzle);
    out = gfx::Format::bgra8Unorm;
    swizzle = gfx::Swizzle();
    return true;
}

// `texels` texels of a 16-bit format (expandsTo8) as bgra8: each channel widened by repeating its
// high bits, alpha 255 for the formats without it.
inline void expand16(uint32_t d3dFormat, const void* source, std::size_t texels, void* destination)
{
    const uint8_t* in = static_cast<const uint8_t*>(source);
    uint8_t* out = static_cast<uint8_t*>(destination);
    for (std::size_t i = 0; i < texels; ++i, in += 2, out += 4)
    {
        const uint32_t v = uint32_t(in[0]) | uint32_t(in[1]) << 8;
        uint32_t r, g, b, a = 255;
        if (d3dFormat == d3dR5G6B5)
        {
            r = v >> 11 & 31; g = v >> 5 & 63; b = v & 31;
            r = r << 3 | r >> 2; g = g << 2 | g >> 4; b = b << 3 | b >> 2;
        }
        else if (d3dFormat == d3dA1R5G5B5 || d3dFormat == d3dX1R5G5B5)
        {
            r = v >> 10 & 31; g = v >> 5 & 31; b = v & 31;
            r = r << 3 | r >> 2; g = g << 3 | g >> 2; b = b << 3 | b >> 2;
            if (d3dFormat == d3dA1R5G5B5)
                a = (v & 0x8000u) ? 255 : 0;
        }
        else
        {
            r = (v >> 8 & 15) * 17; g = (v >> 4 & 15) * 17; b = (v & 15) * 17;
            if (d3dFormat == d3dA4R4G4B4)
                a = (v >> 12 & 15) * 17;
        }
        out[0] = uint8_t(b);
        out[1] = uint8_t(g);
        out[2] = uint8_t(r);
        out[3] = uint8_t(a);
    }
}

// The inverse of expand16: bgra8 texels packed into the 16-bit format, rounded to nearest; the unused
// bit of the X formats is set.
inline void pack16(uint32_t d3dFormat, const void* source, std::size_t texels, void* destination)
{
    const uint8_t* in = static_cast<const uint8_t*>(source);
    uint8_t* out = static_cast<uint8_t*>(destination);
    auto q = [](uint32_t c, uint32_t max) { return (c * max + 127) / 255; };
    for (std::size_t i = 0; i < texels; ++i, in += 4, out += 2)
    {
        const uint32_t b = in[0], g = in[1], r = in[2], a = in[3];
        uint32_t v;
        if (d3dFormat == d3dR5G6B5)
            v = q(r, 31) << 11 | q(g, 63) << 5 | q(b, 31);
        else if (d3dFormat == d3dA1R5G5B5 || d3dFormat == d3dX1R5G5B5)
            v = (d3dFormat == d3dX1R5G5B5 || a >= 128 ? 0x8000u : 0u) | q(r, 31) << 10 | q(g, 31) << 5 | q(b, 31);
        else
            v = (d3dFormat == d3dX4R4G4B4 ? 15u : q(a, 15)) << 12 | q(r, 15) << 8 | q(g, 15) << 4 | q(b, 15);
        out[0] = uint8_t(v);
        out[1] = uint8_t(v >> 8);
    }
}

} // namespace texture
} // namespace rendvk

#endif // RENDVK_TEXTURE_FORMATS_H
