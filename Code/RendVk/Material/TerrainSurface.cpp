// rend-rewrite M3.10, M4.3: the terrain surface; see TerrainSurface.h.
#include "TerrainSurface.h"

#include "../D3D9Off/Bridge.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace rendvk {
namespace material {
namespace terrain {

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

gpu::float4 scale(const Mapping& m)
{
    return f4(m.topScale, m.sideScale[0], m.sideScale[1], m.sideOffset);
}

uint32_t projection(const Mapping& m)
{
    return m.projection == Projection::triplanar ? gpu::kProjectionTriplanar : gpu::kProjectionTop;
}

uint32_t descriptor(gfx::Device* device, gfx::Texture t)
{
    return device && t ? device->descriptor(t) : 0;
}

gpu::TerrainMap map(const Map& m, uint32_t texture)
{
    gpu::TerrainMap r{};
    r.texture.x = m.texture ? texture : 0u;
    r.placement = f4(m.originX, m.originZ, m.spacingX > 0.0f ? 1.0f / m.spacingX : 0.0f,
                     m.spacingZ > 0.0f ? 1.0f / m.spacingZ : 0.0f);
    return r;
}

} // namespace

ModelId model()
{
    static ModelId id = kNoModel;
    if (id == kNoModel)
    {
        ModelDesc desc;
        desc.name = "terrain";
        desc.blockBytes = sizeof(Block);
        id = registerModel(desc);
    }
    return id;
}

// BF2_REND_VK_TERRAIN_FADE=start,end, read once: replaces the default fade distances (those of
// instances whose content sets none).
void fadeOverride(float fade[2])
{
    static int read = 0;
    static float value[2] = {0.0f, 0.0f};
    if (!read)
    {
        read = -1;
        const char* env = std::getenv("BF2_REND_VK_TERRAIN_FADE");
        if (env && std::sscanf(env, "%f,%f", &value[0], &value[1]) == 2)
        {
            read = 1;
            std::fprintf(stderr, "[rend-vk] material: terrain surface: the default fade is %.0f to %.0f m "
                         "(BF2_REND_VK_TERRAIN_FADE)\n", value[0], value[1]);
            std::fflush(stderr);
        }
        else if (env)
        {
            std::fprintf(stderr, "[rend-vk] material: terrain surface: BF2_REND_VK_TERRAIN_FADE=%s is not start,end; "
                         "ignored\n", env);
            std::fflush(stderr);
        }
    }
    if (read > 0 && fade[0] == kDefaultFadeStart && fade[1] == kDefaultFadeEnd)
    {
        fade[0] = value[0];
        fade[1] = value[1];
    }
}

Block block(const Desc& desc)
{
    gfx::Device* const device = bridge::device();
    Block b{};
    gpu::TerrainSurface& s = b.surface;
    const uint32_t layers = std::min<uint32_t>(desc.layerCount, gpu::kTerrainLayers);
    s.header.x = layers;
    s.header.y = device ? device->sampler(desc.layerSampler) : 0;
    s.header.z = device ? device->sampler(desc.mapSampler) : 0;
    float fade[2] = {desc.fadeStart, desc.fadeEnd};
    fadeOverride(fade);
    s.fade = f4(fade[0], fade[1], desc.farRoughness, desc.farSpecularOcclusion);
    s.triplanar = f4(desc.triplanarThresholds[0], desc.triplanarThresholds[1], desc.triplanarThresholds[2], 0.0f);
    for (int v = 0; v < kVariations; ++v)
    {
        const Variation& in = desc.variations[v];
        s.variation[v].x = descriptor(device, in.texture);
        s.variation[v].y = uint32_t(in.topChannel & 3u) | (uint32_t(in.sideChannel & 3u) << 8) |
                           (uint32_t(in.strengthChannel & 3u) << 16);
        s.variation[v].z = projection(in.mapping);
        s.variationScale[v] = scale(in.mapping);
        s.variationShape[v] = f4(in.nearStrength, in.contrast, 0.0f, 0.0f);
    }
    for (uint32_t i = 0; i < layers; ++i)
    {
        const Layer& in = desc.layers[i];
        gpu::TerrainLayer& l = b.layers[i];
        l.textures.x = colourDescriptor(in.colour, desc.name, "layer colour");
        l.textures.y = descriptor(device, in.normal);
        l.textures.z = colourDescriptor(in.sideColour, desc.name, "layer side colour");
        l.textures.w = descriptor(device, in.sideNormal);
        l.colour = f4(in.colourFactor[0], in.colourFactor[1], in.colourFactor[2], in.roughness);
        l.scale = scale(in.mapping);
        l.params.x = projection(in.mapping);
        l.params.y = in.weightSlice;
        l.params.z = in.weightChannel & 3u;
        l.params.w = in.farColourFromMean ? gpu::kTerrainFarFromMean : 0u;
        l.shape = f4(in.normalScale, in.specularOcclusion,
                     in.farSpecularOcclusion < 0.0f ? in.specularOcclusion : in.farSpecularOcclusion,
                     std::max(in.puddles, 0.0f));
        l.fadeTo = f4(in.farColour[0], in.farColour[1], in.farColour[2],
                      in.farRoughness < 0.0f ? in.roughness : in.farRoughness);
    }
    s.macro = map(desc.macro, colourDescriptor(desc.macro.texture, desc.name, "macro colour"));
    s.weights = map(desc.weights, descriptor(device, desc.weights.texture));
    s.weights.texture.y = std::min<uint32_t>(desc.weightSlices, gpu::kTerrainWeightSlices);
    s.strength = map(desc.strength, descriptor(device, desc.strength.texture));
    s.baked = map(desc.baked, descriptor(device, desc.baked.texture));
    s.baked.texture.y = uint32_t(desc.shadowChannel) | (uint32_t(desc.occlusionChannel) << 8) |
                        (uint32_t(desc.lightChannel) << 16);
    s.bakedLight = f4(desc.light[0], desc.light[1], desc.light[2], 0.0f);
    return b;
}

Instance create(const Desc& desc)
{
    const Block b = block(desc);
    return material::create(model(), State(), &b, sizeof(b), desc.name);
}

bool update(Instance instance, const Desc& desc)
{
    const Block b = block(desc);
    return material::update(instance, &b, sizeof(b));
}

} // namespace terrain
} // namespace material
} // namespace rendvk
