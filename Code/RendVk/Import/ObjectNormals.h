// rend-rewrite M3.12: object-space normal maps converted to tangent space, part of the retail layer
// (README, Rules).
//
// Retail's skinned meshes mostly carry object-space normal maps (`_b_os`): each texel holds the
// surface normal in the mesh's bind pose, which retail's shader turns by the vertex's first bone.
// The native material takes tangent-space normal maps only, so the import converts these: it reads
// the map's top level back from the GPU, renders the mesh's triangles into the map's texture space,
// and at every texel a triangle covers it expresses the object-space normal in the tangent frame
// interpolated from the triangle's vertices (normal, tangent and the bitangent's sign, as the scene
// builds it: bitangent = sign * cross(normal, tangent)). Mirrored geometry (a left arm sharing the
// right arm's texels, a pouch mirrored up or down) reads normals made for the other copy, so each
// triangle takes the mirror across x, y or z under which the map clearly fits its vertex normals
// better. Texels no triangle covers take the average of
// their covered neighbours, spread outwards a few texels, so filtering and the smaller levels do
// not pull in unrelated values. The result is a BC5 texture (x and y; the shader rebuilds z) with
// a full mip chain built from the converted normals. The map's alpha (retail's gloss) is not kept.
//
// The map's top level is read back on the calling thread; the rest of the work (decoding, the
// conversion, the mip chain and the BC5 encoding, a few hundred milliseconds for a 1024 by 1024 map)
// runs on a worker thread, and poll() makes the texture once it is done, so loading a soldier does
// not stall a frame. Until then the material has no normal map.
//
// A map shared by several meshes is converted once, from the first mesh that asks, and reused; each
// later mesh is checked against it (its own conversion compared, over the texels it covers, with the
// one in use, also on a worker) and the agreement is logged. Conversions live until their last owner
// releases them, and are made again when the source texture gets a new image (a reload).
// Design: docs/subsystems/renderer/ (M3.12).
#ifndef RENDVK_IMPORT_OBJECT_NORMALS_H
#define RENDVK_IMPORT_OBJECT_NORMALS_H

#include "../Gfx/Resources.h"
#include "../Lod/Lod.h"

#include <cstdint>

namespace dice {
namespace hfe {
namespace dx9rend {
struct EngineTexture;
}
}
}

namespace rendvk {
namespace retail {
namespace normals {

// The triangles a map is converted over: `ranges` of the triangle lists in `indices`, each index
// added to its range's vertex offset; per vertex its normal (three floats), tangent (four: x, y, z
// and the bitangent's sign) and texture coordinates (two).
struct Mesh
{
    const float* normals = nullptr;
    const float* tangents = nullptr;
    const float* texcoords = nullptr;
    uint32_t vertexCount = 0;
    const uint16_t* indices = nullptr;
    uint32_t indexCount = 0;
    const lod::Range* ranges = nullptr;
    uint32_t rangeCount = 0;
    const char* name = nullptr;  // for logs
    const char* map = nullptr;   // the source map's path, for logs
};

// The tangent-space conversion of `source`'s current image over `mesh`, held for `owner`. The null
// handle while the source has no image, while the conversion runs (the first call starts it), and,
// after logging why, for a format that cannot be read or a failed readback.
gfx::Texture tangentSpace(const ::dice::hfe::dx9rend::EngineTexture* source, const Mesh& mesh, const void* owner);

// Makes the textures of the conversions that finished on their workers. Returns true if any did, so
// the caller rebuilds the materials that use them. Called once a frame.
bool poll();

// Drops every conversion `owner` holds; one that no owner holds any more is destroyed.
void release(const void* owner);

} // namespace normals
} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_OBJECT_NORMALS_H
