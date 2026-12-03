// rend-rewrite M6.16: image files decoded in memory, for the images Swiff loads by name (the menu's
// PNG and JPEG images, the maps' DDS images, downloaded server logos). No D3D type appears in this
// header. Design: docs/subsystems/renderer/ (M6.16, decision 11).
#ifndef RENDVK_TEXTURE_IMAGEFILE_H
#define RENDVK_TEXTURE_IMAGEFILE_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rendvk {
namespace texture {

// The first level of an image file. PNG, JPEG, TGA and BMP images are decoded to 8-bit RGBA, in that
// byte order (the D3D9 format A8B8G8R8); an image without alpha has alpha 255 and a grey one has its
// grey in red, green and blue. A DDS file keeps its own format (the D3D9 format readDdsHeader names)
// and only its first level; a palettized one (P8, A8P8) is expanded to 8-bit RGBA as D3DX expands it.
struct DecodedImage
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t d3dFormat = 0;
    uint32_t rowPitch = 0;              // bytes between rows (of 4x4 blocks for a DXT format)
    std::vector<unsigned char> pixels;
};

// Decodes `size` bytes of an image file. Returns false with `why` set for a file that is not one of
// those formats, a variant this reader does not take (TGA colour maps, compressed BMP, a DDS cube or
// volume), or a damaged file.
bool decodeImage(const void* data, size_t size, DecodedImage& out, const char*& why);

} // namespace texture
} // namespace rendvk

#endif // RENDVK_TEXTURE_IMAGEFILE_H
