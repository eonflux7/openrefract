// rend-rewrite M5.4: the foliage surface; see Foliage.h.
#include "Foliage.h"

#include "../D3D9Off/Bridge.h"
#include "../Texture/Coverage.h"

#include <algorithm>

namespace rendvk {
namespace material {
namespace foliage {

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

// A cut-out instance's base colour texture keeps its coverage at the cutoff, in texel alpha.
void preserveCoverage(const Desc& desc, AlphaMode alpha)
{
    if (alpha != AlphaMode::cutout || !desc.baseColour || desc.baseColourFactor[3] <= 0.0f)
        return;
    coverage::preserve(desc.baseColour, desc.alphaCutoff / desc.baseColourFactor[3], desc.name);
}

} // namespace

ModelId model()
{
    static ModelId id = kNoModel;
    if (id == kNoModel)
    {
        ModelDesc desc;
        desc.name = "foliage";
        desc.blockBytes = sizeof(gpu::FoliageSurface);
        id = registerModel(desc);
    }
    return id;
}

gpu::FoliageSurface block(const Desc& desc)
{
    gpu::FoliageSurface b{};
    const float* const c = desc.baseColourFactor;
    b.baseColour = f4(c[0], c[1], c[2], c[3]);
    const float* const t = desc.transmissionColour;
    b.transmission = f4(std::min(t[0], 1.0f), std::min(t[1], 1.0f), std::min(t[2], 1.0f),
                        std::max(0.0f, std::min(desc.transmissionStrength, 1.0f)));
    b.surface = f4(desc.roughness[0], desc.roughness[1], desc.occlusionStrength, desc.vertexOcclusionStrength);
    b.shape = f4(desc.normalScale, desc.alphaCutoff, 0.0f, 0.0f);
    b.uvTransform = f4(desc.uvTransform[0], desc.uvTransform[1], desc.uvTransform[2], desc.uvTransform[3]);
    b.reflection = f4(desc.specularOcclusion, 0.0f, 0.0f, 0.0f);
    b.params.y = desc.texcoordSet;
    b.params.z = desc.volumeNormals ? gpu::kFoliageVolumeNormals : 0u;
    b.params.w = alphaMode(desc.state.alpha);

    gfx::Device* const device = bridge::device();
    if (!device)
        return b;
    b.textures.x = colourDescriptor(desc.baseColour, desc.name, "base colour");
    b.textures.y = device->descriptor(desc.normal);
    b.textures.z = device->descriptor(desc.orm);
    b.textures.w = device->descriptor(desc.transmission);
    b.params.x = device->sampler(desc.sampler);
    return b;
}

Instance create(const Desc& desc)
{
    const gpu::FoliageSurface b = block(desc);
    preserveCoverage(desc, desc.state.alpha);
    return material::create(model(), desc.state, &b, sizeof(b), desc.name);
}

bool update(Instance instance, const Desc& desc)
{
    gpu::FoliageSurface b = block(desc);
    const AlphaMode alpha = material::state(instance).alpha;  // the pipeline's, which stays
    b.params.w = alphaMode(alpha);
    preserveCoverage(desc, alpha);
    return material::update(instance, &b, sizeof(b));
}

} // namespace foliage
} // namespace material
} // namespace rendvk
