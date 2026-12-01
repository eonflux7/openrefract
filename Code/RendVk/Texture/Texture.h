// rend-rewrite M2.5: the renderer's textures on the GPU.
//
// A texture loaded from a file (TextureManager::loadTextureFromFile, the Vulkan version in
// Texture/TextureManagerLoad.inc) goes straight into a gfx::Texture held by its EngineTexture, and
// has no D3D9 texture. A texture made by code (TextureManager::create2DOrVolumeTexture,
// createCubeTexture, Swiff, the high-DPI font atlases) is a D3D9 stand-in texture whose GPU copy the
// bridge keeps (D3D9Off/Bridge.h). Draw halves take either through texture::of. No D3D type
// appears in this header. Design: docs/rend-rewrite/ (M2.5).
#ifndef RENDVK_TEXTURE_TEXTURE_H
#define RENDVK_TEXTURE_TEXTURE_H

#include "../Gfx/Resources.h"

#include <cstddef>
#include <cstdint>

namespace dice {
namespace hfe {
namespace dx9rend {
struct EngineTexture;
}
}
}

namespace rendvk {
namespace texture {

// The GPU texture a draw samples for one of the renderer's textures: the image of a file load, or
// the bridge's copy of a code-made D3D9 texture (uploaded now if it changed). The null handle for a
// null texture, a file whose load was skipped, or a D3D9 texture without a GPU copy (the bridge
// logs those).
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
// Logs a file loaded as a stand-in texture into the system-memory pool, once per name, to stderr.
void logStandIn(const char* name);

} // namespace texture
} // namespace rendvk

#endif // RENDVK_TEXTURE_TEXTURE_H
