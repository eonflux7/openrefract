// rend-rewrite M6.16: image files decoded in memory (ImageFile.h). PNG through libpng and JPEG
// through libjpeg, without gamma or colour-profile conversion; TGA and BMP read here; DDS through the
// texture module's header reader. Built into the renderer image.
#include "ImageFile.h"
#include "Texture.h"

#include <png.h>
#include <jpeglib.h>

#include <algorithm>
#include <csetjmp>
#include <cstdio>
#include <cstring>
#include <memory>

namespace rendvk {
namespace texture {

namespace {

constexpr uint32_t kMaxSide = 16384;
constexpr uint32_t kA8B8G8R8 = 32;

uint32_t le16(const unsigned char* p)
{
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8;
}

uint32_t le32(const unsigned char* p)
{
    return le16(p) | le16(p + 2) << 16;
}

bool sized(DecodedImage& out, uint32_t width, uint32_t height)
{
    if (!width || !height || width > kMaxSide || height > kMaxSide)
        return false;
    out.width = width;
    out.height = height;
    out.d3dFormat = kA8B8G8R8;
    out.rowPitch = width * 4u;
    out.pixels.assign(static_cast<size_t>(out.rowPitch) * height, 0);
    return true;
}

// PNG -------------------------------------------------------------------------------------------

struct PngSource
{
    const unsigned char* data;
    size_t size;
    size_t at;
};

void pngRead(png_structp png, png_bytep into, png_size_t bytes)
{
    PngSource* const source = static_cast<PngSource*>(png_get_io_ptr(png));
    if (bytes > source->size - source->at)
        png_error(png, "truncated");
    std::memcpy(into, source->data + source->at, bytes);
    source->at += bytes;
}

void pngWarning(png_structp, png_const_charp)
{
}

bool decodePng(const unsigned char* data, size_t size, DecodedImage& out, const char*& why)
{
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, pngWarning);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    if (!info)
    {
        png_destroy_read_struct(&png, nullptr, nullptr);
        why = "libpng could not start";
        return false;
    }
    PngSource source = {data, size, 0};
    // Everything libpng's longjmp can skip is made before the jump target, or lives in `out`.
    std::vector<png_bytep> rows;
    if (setjmp(png_jmpbuf(png)))
    {
        png_destroy_read_struct(&png, &info, nullptr);
        why = "a damaged PNG file";
        return false;
    }
    png_set_read_fn(png, &source, pngRead);
    png_read_info(png, info);
    const uint32_t width = png_get_image_width(png, info);
    const uint32_t height = png_get_image_height(png, info);
    const int type = png_get_color_type(png, info);
    if (png_get_bit_depth(png, info) == 16)
        png_set_strip_16(png);
    if (type == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png);
    if (type == PNG_COLOR_TYPE_GRAY && png_get_bit_depth(png, info) < 8)
        png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS))
        png_set_tRNS_to_alpha(png);
    if (type == PNG_COLOR_TYPE_GRAY || type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    png_set_interlace_handling(png);
    png_read_update_info(png, info);
    if (!sized(out, width, height) || png_get_rowbytes(png, info) != out.rowPitch)
    {
        png_destroy_read_struct(&png, &info, nullptr);
        why = "a PNG file of an unexpected size or layout";
        return false;
    }
    rows.resize(height);
    for (uint32_t y = 0; y < height; ++y)
        rows[y] = out.pixels.data() + static_cast<size_t>(y) * out.rowPitch;
    png_read_image(png, rows.data());
    png_read_end(png, nullptr);
    png_destroy_read_struct(&png, &info, nullptr);
    return true;
}

// JPEG ------------------------------------------------------------------------------------------

struct JpegError
{
    jpeg_error_mgr base;
    std::jmp_buf jump;
};

void jpegFail(j_common_ptr codec)
{
    std::longjmp(reinterpret_cast<JpegError*>(codec->err)->jump, 1);
}

void jpegMessage(j_common_ptr, int)
{
}

struct JpegReader
{
    jpeg_decompress_struct codec;
    JpegError error;
    std::vector<unsigned char> row;
    bool created = false;
    ~JpegReader()
    {
        if (created)
            jpeg_destroy_decompress(&codec);
    }
};

bool decodeJpeg(const unsigned char* data, size_t size, DecodedImage& out, const char*& why)
{
    // On the heap, so that libjpeg's longjmp leaves nothing of it in changed automatic variables.
    std::unique_ptr<JpegReader> r(new JpegReader);
    std::memset(&r->codec, 0, sizeof(r->codec));
    r->codec.err = jpeg_std_error(&r->error.base);
    r->error.base.error_exit = jpegFail;
    r->error.base.emit_message = jpegMessage;
    why = "a damaged JPEG file";
    if (setjmp(r->error.jump))
        return false;
    jpeg_create_decompress(&r->codec);
    r->created = true;
    jpeg_mem_src(&r->codec, const_cast<unsigned char*>(data), static_cast<unsigned long>(size));
    if (jpeg_read_header(&r->codec, TRUE) != JPEG_HEADER_OK)
        return false;
    const J_COLOR_SPACE space = r->codec.jpeg_color_space;
    if (space == JCS_CMYK || space == JCS_YCCK)
    {
        why = "a CMYK JPEG file";
        return false;
    }
    r->codec.out_color_space = space == JCS_GRAYSCALE ? JCS_GRAYSCALE : JCS_RGB;
    if (!jpeg_start_decompress(&r->codec) || !sized(out, r->codec.output_width, r->codec.output_height))
        return false;
    const unsigned int components = static_cast<unsigned int>(r->codec.output_components);
    r->row.resize(static_cast<size_t>(out.width) * components);
    while (r->codec.output_scanline < r->codec.output_height)
    {
        unsigned char* const dst = out.pixels.data() + static_cast<size_t>(r->codec.output_scanline) * out.rowPitch;
        JSAMPROW next = r->row.data();
        if (jpeg_read_scanlines(&r->codec, &next, 1) != 1)
            return false;
        for (uint32_t x = 0; x < out.width; ++x)
        {
            const unsigned char* const src = r->row.data() + x * components;
            dst[x * 4 + 0] = src[0];
            dst[x * 4 + 1] = components == 1 ? src[0] : src[1];
            dst[x * 4 + 2] = components == 1 ? src[0] : src[2];
            dst[x * 4 + 3] = 0xFF;
        }
    }
    jpeg_finish_decompress(&r->codec);
    return true;
}

// TGA -------------------------------------------------------------------------------------------

// Uncompressed and run-length truecolour (24 and 32 bits) and grey (8 bits) images.
bool decodeTga(const unsigned char* data, size_t size, DecodedImage& out, const char*& why)
{
    why = "a TGA file this reader does not take";
    if (size < 18)
        return false;
    const uint32_t idLength = data[0];
    const uint32_t mapType = data[1];
    const uint32_t type = data[2];
    const uint32_t bits = data[16];
    const uint32_t descriptor = data[17];
    const bool rle = type == 10 || type == 11;
    const bool grey = type == 3 || type == 11;
    if (mapType != 0 || !(type == 2 || type == 3 || type == 10 || type == 11) ||
        (grey ? bits != 8 : (bits != 24 && bits != 32)))
        return false;
    if (!sized(out, le16(data + 12), le16(data + 14)))
        return false;
    const uint32_t bytes = bits / 8u;
    size_t at = 18 + idLength;
    const size_t texels = static_cast<size_t>(out.width) * out.height;
    std::vector<unsigned char> raw(texels * bytes);
    for (size_t t = 0; t < texels;)
    {
        size_t run = 1;
        bool repeat = false;
        if (rle)
        {
            if (at >= size)
                return false;
            run = (data[at] & 0x7Fu) + 1u;
            repeat = (data[at] & 0x80u) != 0;
            ++at;
        }
        else
            run = texels;
        run = std::min(run, texels - t);
        const size_t take = repeat ? bytes : run * bytes;
        if (take > size - at)
            return false;
        for (size_t i = 0; i < run; ++i)
            std::memcpy(raw.data() + (t + i) * bytes, data + at + (repeat ? 0 : i * bytes), bytes);
        at += take;
        t += run;
    }
    const bool topDown = (descriptor & 0x20u) != 0;
    const bool rightToLeft = (descriptor & 0x10u) != 0;
    for (uint32_t y = 0; y < out.height; ++y)
        for (uint32_t x = 0; x < out.width; ++x)
        {
            const uint32_t sx = rightToLeft ? out.width - 1 - x : x;
            const uint32_t sy = topDown ? y : out.height - 1 - y;
            const unsigned char* const src = raw.data() + (static_cast<size_t>(sy) * out.width + sx) * bytes;
            unsigned char* const dst = out.pixels.data() + static_cast<size_t>(y) * out.rowPitch + x * 4u;
            dst[0] = grey ? src[0] : src[2];
            dst[1] = grey ? src[0] : src[1];
            dst[2] = src[0];
            dst[3] = bytes == 4 ? src[3] : 0xFF;
        }
    return true;
}

// BMP -------------------------------------------------------------------------------------------

// Uncompressed 24- and 32-bit images (BITMAPINFOHEADER and later headers).
bool decodeBmp(const unsigned char* data, size_t size, DecodedImage& out, const char*& why)
{
    why = "a BMP file this reader does not take";
    if (size < 54)
        return false;
    const uint32_t pixelsAt = le32(data + 10);
    const uint32_t width = le32(data + 18);
    const int32_t rawHeight = static_cast<int32_t>(le32(data + 22));
    const uint32_t bits = le16(data + 28);
    const uint32_t compression = le32(data + 30);
    if ((bits != 24 && bits != 32) || (compression != 0 && !(compression == 3 && bits == 32)))
        return false;
    const bool topDown = rawHeight < 0;
    const uint32_t height = static_cast<uint32_t>(topDown ? -static_cast<int64_t>(rawHeight) : rawHeight);
    if (!sized(out, width, height))
        return false;
    const size_t stride = (static_cast<size_t>(width) * (bits / 8u) + 3u) & ~static_cast<size_t>(3);
    if (pixelsAt > size || stride * height > size - pixelsAt)
        return false;
    for (uint32_t y = 0; y < height; ++y)
    {
        const unsigned char* const row = data + pixelsAt + stride * (topDown ? y : height - 1 - y);
        unsigned char* const dst = out.pixels.data() + static_cast<size_t>(y) * out.rowPitch;
        for (uint32_t x = 0; x < width; ++x)
        {
            const unsigned char* const src = row + x * (bits / 8u);
            dst[x * 4 + 0] = src[2];
            dst[x * 4 + 1] = src[1];
            dst[x * 4 + 2] = src[0];
            dst[x * 4 + 3] = 0xFF;  // a 32-bit BMP's fourth byte is not alpha unless a mask says so
        }
    }
    return true;
}

// DDS -------------------------------------------------------------------------------------------

// An 8-bit palettized image (P8, or A8P8 with its own alpha byte), as D3DX reads one: the 256
// palette entries after the header are red, green, blue and alpha bytes (PALETTEENTRY, alpha in
// peFlags), each texel expanded to its entry.
bool decodePalettized(const unsigned char* data, size_t size, DecodedImage& out, const char*& why)
{
    const uint32_t indexBytes = le32(data + 88) / 8u;
    const uint32_t caps2 = le32(data + 112);
    why = "a palettized DDS file this reader does not take";
    if ((indexBytes != 1 && indexBytes != 2) || (caps2 & 0x200u) || (caps2 & 0x200000u) || size < 128 + 1024)
        return false;
    if (!sized(out, le32(data + 16), le32(data + 12)))
        return false;
    const unsigned char* const palette = data + 128;
    const size_t row = static_cast<size_t>(out.width) * indexBytes;
    const bool pitched = (le32(data + 8) & 0x8u) != 0 && le32(data + 20) >= row;
    const size_t fileRow = pitched ? le32(data + 20) : row;
    if (fileRow * out.height > size - 128 - 1024)
    {
        why = "a truncated DDS file";
        return false;
    }
    for (uint32_t y = 0; y < out.height; ++y)
        for (uint32_t x = 0; x < out.width; ++x)
        {
            const unsigned char* const index = data + 128 + 1024 + y * fileRow + x * indexBytes;
            const unsigned char* const colour = palette + index[0] * 4u;
            unsigned char* const dst = out.pixels.data() + static_cast<size_t>(y) * out.rowPitch + x * 4u;
            dst[0] = colour[0];
            dst[1] = colour[1];
            dst[2] = colour[2];
            dst[3] = indexBytes == 2 ? index[1] : colour[3];
        }
    return true;
}

bool decodeDds(const unsigned char* data, size_t size, DecodedImage& out, const char*& why)
{
    if (size >= 128 && (le32(data + 80) & 0x20u))  // DDPF_PALETTEINDEXED8
        return decodePalettized(data, size, out, why);
    DdsInfo dds;
    if (!readDdsHeader(data, size, dds, why))
        return false;
    if (dds.resourceType != 3)
    {
        why = "a DDS cube or volume";
        return false;
    }
    if (dds.width > kMaxSide || dds.height > kMaxSide || !canMake(dds.format))
    {
        why = "a DDS file of a size or format with no GPU texture";
        return false;
    }
    // The DXT and ATI1 formats are FourCCs, far above every numbered D3D9 format; their rows are of
    // 4x4 blocks. An uncompressed file may state a wider row pitch (DDSD_PITCH), as D3DX honours.
    const bool blocks = dds.format >= 0x31000000u;
    const uint32_t rows = blocks ? (dds.height + 3u) / 4u : dds.height;
    const uint64_t tight = cpuLevelBytes(dds.format, dds.width, dds.height, 1) / rows;
    const uint32_t stated = le32(data + 20);
    const uint64_t pitch = !blocks && (le32(data + 8) & 0x8u) && stated >= tight ? stated : tight;
    if (pitch * rows > size - 128)
    {
        why = "a truncated DDS file";
        return false;
    }
    out.width = dds.width;
    out.height = dds.height;
    out.d3dFormat = dds.format;
    out.rowPitch = static_cast<uint32_t>(pitch);
    out.pixels.assign(data + 128, data + 128 + pitch * rows);
    return true;
}

} // namespace

bool decodeImage(const void* data, size_t size, DecodedImage& out, const char*& why)
{
    const unsigned char* const p = static_cast<const unsigned char*>(data);
    out = DecodedImage();
    if (!p || size < 4)
    {
        why = "an empty file";
        return false;
    }
    if (size >= 8 && !png_sig_cmp(p, 0, 8))
        return decodePng(p, size, out, why);
    if (p[0] == 0xFF && p[1] == 0xD8)
        return decodeJpeg(p, size, out, why);
    if (std::memcmp(p, "DDS ", 4) == 0)
        return decodeDds(p, size, out, why);
    if (p[0] == 'B' && p[1] == 'M')
        return decodeBmp(p, size, out, why);
    // TGA has no signature; it is the last format tried.
    return decodeTga(p, size, out, why);
}

} // namespace texture
} // namespace rendvk
