// rend-rewrite M2.5: the renderer's textures on the GPU.
//
// Every texture of the renderer is a gfx::Texture; none has a D3D9 texture (M6.16). A texture loaded
// from a file (TextureManager::loadTextureFromFile, the Vulkan version in
// Texture/TextureManagerLoad.inc) and one made by code (TextureManager::create2DOrVolumeTexture and
// createCubeTexture, Texture/TextureManagerCreate.inc) is held by its EngineTexture; one of the
// system-memory pool, which the GPU never samples, is a CPU image (EngineTexture::cpuImage) that
// copyRegion uploads from. Swiff's images, the movies' frames and the high-DPI font atlases are made
// with createImage2D. Draw halves take an EngineTexture's through texture::of. No D3D type appears
// in this header. Design: docs/subsystems/renderer/ (M2.5, M6.16).
#ifndef RENDVK_TEXTURE_TEXTURE_H
#define RENDVK_TEXTURE_TEXTURE_H

#include "../Gfx/Resources.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dice {
namespace hfe {
namespace dx9rend {
struct EngineTexture;
}
}
}

namespace rendvk {
namespace texture {

// The GPU texture a draw samples for one of the renderer's textures. The null handle for a null
// texture, a file whose load was skipped, and a system-memory texture.
gfx::Texture of(const ::dice::hfe::dx9rend::EngineTexture* tex);

// What a DDS file holds, as D3DX describes it (D3DXIMAGE_INFO without the file format).
struct DdsInfo
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth = 1;          // above 1 for a volume texture only
    uint32_t mipLevels = 1;
    uint32_t format = 0;         // the D3DFORMAT value (Texture/Formats.h)
    uint32_t resourceType = 0;   // D3DRESOURCETYPE: 3 texture, 4 volume, 5 cube
};

// Reads a DDS header: `data` holds the first `size` bytes of the file (at least 128 for a valid
// one). The format follows D3DX's reading of the pixel format: a FourCC is the D3DFORMAT, and the
// RGB, luminance and alpha layouts BF2 content uses map to their D3DFORMAT. Returns false with
// `why` set for data that is not a DDS file, a DX10 header, or a layout with no D3D9 format here.
bool readDdsHeader(const void* data, size_t size, DdsInfo& out, const char*& why);

// The bytes one mip level of a texture of GPU format `format` holds on the GPU, all depth slices
// of a volume; 0 for an unknown format.
uint64_t mipBytes(gfx::Format format, uint32_t width, uint32_t height, uint32_t depth);

// Gives `tex` the GPU texture `gpu` as its image, in place of any D3D9 texture or earlier GPU
// texture it had, and writes the created description as textureAttach does for a D3D9 texture:
// `desc` is width, height, depth, mips, format, resource type and face; the name becomes the
// texture manager's origin label, totalBytes the bytes of its mips; the lock count goes to 0.
void attach(::dice::hfe::dx9rend::EngineTexture* tex, gfx::Texture gpu, const unsigned int desc[7]);

// Gives `tex` the CPU image `levels` (swapped in; `levels` gets the old one) as a system-memory
// texture's image (M6.16), in place of any image it had, and writes `desc` as attach does.
void attachCpu(::dice::hfe::dx9rend::EngineTexture* tex, std::vector<unsigned char>& levels,
               const unsigned int desc[7]);

// What a code-made texture is (M6.16): its size, levels (0: the full chain, as D3D9 reads it), D3D9
// format, resource type (3 texture, 4 volume, 5 cube) and pool (2: system memory, a CPU image).
struct ImageDesc
{
    uint32_t width = 1;
    uint32_t height = 1;
    uint32_t depth = 1;
    uint32_t mipLevels = 1;
    uint32_t d3dFormat = 0;
    uint32_t resourceType = 3;
    int pool = 1;
    const char* name = nullptr;
};

// Whether a texture of D3D9 format `d3dFormat` can be made on the GPU.
bool canMake(uint32_t d3dFormat);

// Gives `tex` a new zeroed image of `image`, a GPU texture or, for the system-memory pool, a CPU
// image, and writes `desc` (textureAttach's created description) into it. Returns false for a
// format with no GPU format or a GPU texture that could not be made; `tex` is then unchanged.
bool makeImage(::dice::hfe::dx9rend::EngineTexture* tex, const ImageDesc& image, const unsigned int desc[7]);

// The bytes one level of a CPU image holds in D3D9 format `d3dFormat` (rows of 4x4 blocks for the
// DXT formats), and those of a whole image of `image`.
uint64_t cpuLevelBytes(uint32_t d3dFormat, uint32_t width, uint32_t height, uint32_t depth);
uint64_t cpuImageBytes(const ImageDesc& image);
// Where one level of one face (0x7FFFFFFF outside a cube) starts in tex's CPU image; ~0 for a level
// or face it does not have.
uint64_t cpuLevelOffset(const ::dice::hfe::dx9rend::EngineTexture* tex, uint32_t mip, uint32_t face);

// A sampled one-level 2D texture of D3D9 format `d3dFormat` holding `pixels` (rows `rowPitch` bytes
// apart), or zeros for null pixels, for images that are not EngineTextures (Swiff's, the movies'
// frames). The null handle, without a log, for a format with no GPU format or no device.
gfx::Texture createImage2D(uint32_t width, uint32_t height, uint32_t d3dFormat, const void* pixels,
                           uint32_t rowPitch, const char* name);

// A new managed-pool EngineTexture (reference count 1) whose one-level GPU texture of D3D9 format
// `d3dFormat` holds `pixels`, rows `rowPitch` bytes apart (M6.16: the high-DPI font atlases). Null
// for a format with no GPU format or no device.
::dice::hfe::dx9rend::EngineTexture* createFilled(uint32_t width, uint32_t height, uint32_t d3dFormat,
                                                  const void* pixels, uint32_t rowPitch);

// D3D9's UpdateSurface between the first levels of two textures (M6.16): the rectangle `rect`
// (left, top, right, bottom; null for the whole source) of the system-memory texture `source` is
// uploaded to the GPU texture `target` at (x, y). Both have the same format. A refusal is counted
// and the first few are logged; returns false then.
bool copyRegion(const ::dice::hfe::dx9rend::EngineTexture* source, const int* rect,
                ::dice::hfe::dx9rend::EngineTexture* target, int x, int y);

// The uploads of code-made images (M6.16), counted by kind for the log at the screen's close.
enum class Upload
{
    created,  // a new image's first contents (makeImage's zeros, createImage2D's pixels)
    region,   // copyRegion
    frame,    // a movie frame
    lock      // an unlocked GPU level of a code-made or loaded texture
};
void countUpload(Upload kind, uint64_t bytes);
// Logs the counts so far: images and bytes of each kind.
void logUploads();

// How many times attach has given a texture an image: a first load, or a reload in place (a changed
// file, a new mip setting) that destroys the old image. Whatever holds a texture's bindless index,
// such as a material instance, takes the current one when this count changes (M3.5).
uint32_t images();

// Counts one file load that reached the GPU, for the running totals the load log line shows.
void countLoad(uint64_t bytes, double seconds);
// The totals so far: textures loaded, their bytes and the seconds spent loading them.
void loadTotals(uint32_t& count, uint64_t& bytes, double& seconds);

// The renderer's texture an effect's texture parameter was last given (M6.3): `effect` is the D3DX
// effect, `parameter` the parameter's handle. For draw halves that read an effect's parameters back,
// since a file-loaded texture has no D3D9 texture the effect could hold. Null for a parameter given
// no texture or one destroyed since.
const ::dice::hfe::dx9rend::EngineTexture* effectTexture(const void* effect, const void* parameter);

// Logs a file that was not loaded and why, once per path and reason, to stderr.
void logSkipped(const char* path, const char* why);

} // namespace texture
} // namespace rendvk

#endif // RENDVK_TEXTURE_TEXTURE_H
