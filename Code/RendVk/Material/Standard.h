// rend-rewrite M3.3: the standard surface, the native shading model for meshes.
//
// Its inputs are base colour, a normal map, roughness and metalness, occlusion, an optional detail
// map (colour and normal, on a texture coordinate set and tiling of its own) and an alpha mode. Its
// block is gpu::StandardSurface (Material/Blocks.h); Shaders/standard.slang evaluates it into the
// inputs the lighting takes (Shaders/material.slang, SurfaceInputs):
//
// - base colour = baseColourFactor * base colour texture; alpha likewise;
// - with a detail map, base colour *= detailColourFactor * detail colour texture (a straight
//   multiply in linear space; a factor above 1 lets a mid-grey detail texture brighten as well as
//   darken);
// - normal = the detail normal map reoriented onto the base normal map (both tangent-space, scaled
//   by their normal scales), in the surface's tangent frame;
// - roughness = mix(roughness[0], roughness[1], ORM green, or the mask);
//   metalness = metalness * ORM blue;
//   occlusion = mix(1, ORM red, occlusionStrength);
// - specular occlusion = specularOcclusion[1], or mix(specularOcclusion[0], specularOcclusion[1],
//   the mask) (SurfaceInputs.specularOcclusion);
// - the mask, when it has a source, is the base colour texture's alpha or the detail colour
//   texture's or the normal map's (Mask): one smoothness channel that moves the roughness and the specular occlusion
//   together, as a smooth surface is both glossier and less hidden by its small-scale geometry.
//
// A texture left null is absent and takes its neutral value (Blocks.h). Colour textures (base and
// detail colour) are sampled through their sRGB views: a colour texture whose format has none is
// refused, logged and drawn as absent, so content must come in a format with an sRGB form.
//
// A native model (README, Rules). Design: docs/subsystems/renderer/ (M3.3).
#ifndef RENDVK_MATERIAL_STANDARD_H
#define RENDVK_MATERIAL_STANDARD_H

#include "Blocks.h"
#include "Material.h"

namespace rendvk {
namespace material {
namespace standard {

struct Desc
{
    const char* name = nullptr;  // for logs; may be null

    gfx::Texture baseColour;
    gfx::Texture normal;
    gfx::Texture orm;  // occlusion, roughness, metalness in red, green, blue
    gfx::Texture detailColour;
    gfx::Texture detailNormal;

    float baseColourFactor[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // linear RGB, alpha
    float detailColourFactor[3] = {1.0f, 1.0f, 1.0f};      // linear RGB
    float roughness[2] = {1.0f, 1.0f};                     // at ORM green 0 and 1
    float metalness = 0.0f;
    float occlusionStrength = 1.0f;
    float normalScale = 1.0f;
    float detailNormalScale = 1.0f;
    float alphaCutoff = 0.5f;  // AlphaMode::cutout
    // The specular occlusion, 0..1 (SurfaceInputs.specularOcclusion): at mask 0 and 1 with a mask,
    // otherwise [1] alone.
    float specularOcclusion[2] = {1.0f, 1.0f};

    // The mask's source (Blocks.h, kStandardMask*). With the base colour's alpha, the alpha is the
    // base colour factor's alone.
    enum class Mask : uint8_t
    {
        none,
        baseAlpha,
        detailAlpha,
        normalAlpha,
    };
    Mask mask = Mask::none;
    // The alpha from the base colour's brightness (kStandardAlphaFromBrightness).
    bool alphaFromBrightness = false;
    // The alpha also times the detail colour texture's alpha (kStandardAlphaTimesDetail).
    bool alphaTimesDetail = false;

    // Texture coordinates: the set the geometry provides (0 to 7) and its transform, uv * xy + zw.
    // With an animation set (0 to 7), the main coordinates are animated: set texcoordSet plus set
    // animationSet through the instance's texture transform the vertex names
    // (gpuscene::setTextureTransforms), before the uv transform. kNoAnimation: not animated.
    static const uint8_t kNoAnimation = 0xFF;
    uint8_t texcoordSet = 0;
    uint8_t animationSet = kNoAnimation;
    float uvTransform[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    uint8_t detailTexcoordSet = 0;
    float detailUvTransform[4] = {1.0f, 1.0f, 0.0f, 0.0f};

    // Linear filtering, wrapping, anisotropic, with the detail bias (M6.4).
    gfx::SamplerDesc sampler = defaultSampler();
    State state;

    static gfx::SamplerDesc defaultSampler()
    {
        gfx::SamplerDesc s;
        s.maxAnisotropy = 8;
        s.detailBias = true;
        return s;
    }
};

// The model's id; registers it on the first call.
ModelId model();

// The block of `desc`, with its textures' table indices. Needs the graphics device for the
// indices and the sampler: without one every texture is absent.
gpu::StandardSurface block(const Desc& desc);

// Creates an instance of the standard surface (Material.h, create).
Instance create(const Desc& desc);

// Replaces an instance's block with that of `desc`. The pipeline state stays as created: an
// instance whose alpha mode or sidedness changes is destroyed and created again.
bool update(Instance instance, const Desc& desc);

} // namespace standard
} // namespace material
} // namespace rendvk

#endif // RENDVK_MATERIAL_STANDARD_H
