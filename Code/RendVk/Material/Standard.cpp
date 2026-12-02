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
    b.detailColour = f4(desc.detailColourFactor[0], desc.detailColourFactor[1], desc.detailColourFactor[2],
                        desc.specularOcclusion[0]);
    b.surface = f4(desc.roughness[0], desc.roughness[1], desc.metalness, desc.occlusionStrength);
    b.scales = f4(desc.normalScale, desc.detailNormalScale, desc.alphaCutoff, desc.specularOcclusion[1]);
    b.uvTransform = f4(desc.uvTransform);
    b.detailUvTransform = f4(desc.detailUvTransform);
    b.params.z = uint32_t(desc.texcoordSet) | (uint32_t(desc.detailTexcoordSet) << 8) |
                 (uint32_t(desc.animationSet < 8 ? desc.animationSet : Desc::kNoAnimation) << 16);
    const uint32_t mask = desc.mask == Desc::Mask::baseAlpha     ? gpu::kStandardMaskBaseAlpha
                          : desc.mask == Desc::Mask::detailAlpha ? gpu::kStandardMaskDetailAlpha
                          : desc.mask == Desc::Mask::normalAlpha ? gpu::kStandardMaskNormalAlpha
                                                                 : gpu::kStandardMaskNone;
    b.params.z |= mask << gpu::kStandardMaskShift;
    if (desc.alphaFromBrightness)
        b.params.z |= gpu::kStandardAlphaFromBrightness;
    if (desc.alphaTimesDetail)
        b.params.z |= gpu::kStandardAlphaTimesDetail;
    b.params.w = alphaMode(desc.state.alpha);

    gfx::Device* const device = bridge::device();
    if (!device)
        return b;
    b.textures.x = colourDescriptor(desc.baseColour, desc.name, "base colour");
    b.textures.y = device->descriptor(desc.normal);
    b.textures.z = device->descriptor(desc.orm);
    b.textures.w = colourDescriptor(desc.detailColour, desc.name, "detail colour");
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
