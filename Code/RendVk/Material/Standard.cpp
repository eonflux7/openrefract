// rend-rewrite M3.3: the standard surface; see Standard.h.
#include "Standard.h"

#include "../D3D9Off/Bridge.h"

#include <cstdio>

namespace rendvk {
namespace material {
namespace standard {

namespace {

gpu::float4 f4(float x, float y, float z, float w)
{
    gpu::float4 v;
    v.x = x;
    v.y = y;
    v.z = z;
    v.w = w;
    return v;
}

gpu::float4 f4(const float v[4])
{
    return f4(v[0], v[1], v[2], v[3]);
}

uint32_t alphaMode(AlphaMode a)
{
    switch (a)
    {
    case AlphaMode::opaque: return gpu::kAlphaOpaque;
    case AlphaMode::cutout: return gpu::kAlphaCutout;
    case AlphaMode::blended: return gpu::kAlphaBlended;
    }
    return gpu::kAlphaOpaque;
}

// A colour texture's sRGB view; 0 (absent), logged, if it has none.
uint32_t colourTexture(gfx::Device& device, gfx::Texture texture, const char* name, const char* what)
{
    if (!texture)
        return 0;
    const uint32_t index = device.descriptor(texture, gfx::TextureView::srgb);
    if (index)
        return index;
    static unsigned refused = 0;
    if (++refused <= 8)
        std::fprintf(stderr,
                     "[rend-vk] material: %s's %s texture has no sRGB view (its format has no sRGB form); drawn "
                     "without it%s\n",
                     name ? name : "(unnamed)", what, refused == 8 ? " (further ones are not logged)" : "");
    std::fflush(stderr);
    return 0;
}

} // namespace

ModelId model()
{
    static ModelId id = kNoModel;
    if (id == kNoModel)
    {
        ModelDesc desc;
        desc.name = "standard";
        desc.blockBytes = sizeof(gpu::StandardSurface);
        id = registerModel(desc);
    }
    return id;
}

gpu::StandardSurface block(const Desc& desc)
{
    gpu::StandardSurface b{};
    b.baseColour = f4(desc.baseColourFactor);
    b.detailColour = f4(desc.detailColourFactor[0], desc.detailColourFactor[1], desc.detailColourFactor[2], 0.0f);
    b.surface = f4(desc.roughness[0], desc.roughness[1], desc.metalness, desc.occlusionStrength);
    b.scales = f4(desc.normalScale, desc.detailNormalScale, desc.alphaCutoff, 0.0f);
    b.uvTransform = f4(desc.uvTransform);
    b.detailUvTransform = f4(desc.detailUvTransform);
    b.params.z = uint32_t(desc.texcoordSet) | (uint32_t(desc.detailTexcoordSet) << 8);
    b.params.w = alphaMode(desc.state.alpha);

    gfx::Device* const device = bridge::device();
    if (!device)
        return b;
    b.textures.x = colourTexture(*device, desc.baseColour, desc.name, "base colour");
    b.textures.y = device->descriptor(desc.normal);
    b.textures.z = device->descriptor(desc.orm);
    b.textures.w = colourTexture(*device, desc.detailColour, desc.name, "detail colour");
    b.params.x = device->descriptor(desc.detailNormal);
    b.params.y = device->sampler(desc.sampler);
    return b;
}

Instance create(const Desc& desc)
{
    const gpu::StandardSurface b = block(desc);
    return material::create(model(), desc.state, &b, sizeof(b), desc.name);
}

bool update(Instance instance, const Desc& desc)
{
    gpu::StandardSurface b = block(desc);
    b.params.w = alphaMode(material::state(instance).alpha);  // the pipeline's, which stays
    return material::update(instance, &b, sizeof(b));
}

} // namespace standard
} // namespace material
} // namespace rendvk
