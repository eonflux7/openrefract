// rend-rewrite M5.4: the foliage surface, the native shading model for thin plant content: leaves,
// scattered vegetation and other cut-out cards.
//
// Its inputs are base colour, a normal map, roughness and occlusion, an alpha mode, and diffuse
// transmission (M5 decision 13). Its block is gpu::FoliageSurface (Material/Blocks.h);
// Shaders/foliage.slang evaluates it into the lighting's inputs (Shaders/material.slang,
// SurfaceInputs):
//
// - base = baseColourFactor * base colour texture; alpha likewise;
// - strength = transmissionStrength * transmission mask (red; 1 when absent), at most 1;
//   transmission = transmissionColour * base * strength, and the reflected colour is
//   base * (1 - strength), so what a leaf reflects and transmits never exceeds its base colour;
// - normal = the normal map scaled by normalScale, in the surface's tangent frame; two-sided by
//   default, the back face shading with its normal reversed (the scene entries flip it), unless
//   the geometry's normals are volume normals (volumeNormals, M5.5);
// - roughness = mix(roughness[0], roughness[1], ORM green); metalness 0; specular occlusion =
//   specularOcclusion (SurfaceInputs.specularOcclusion);
// - occlusion = mix(1, ORM red, occlusionStrength) * mix(1, the vertex's occlusion,
//   vertexOcclusionStrength); the vertex's comes from the geometry (mesh::Usage::foliage), 1 when
//   it has none.
//
// The lighting (Shaders/lighting.slang) lights the transmission from the back face: the sun and the
// environment about the reversed normal. A forward-scattering lobe has a place in the block for M6
// and is not read.
//
// A cut-out instance asks for coverage-preserving mips of its base colour texture
// (Texture/Coverage.h) at its cutoff, so the leaves keep their density with distance.
//
// A native model (README, Rules). Design: docs/subsystems/renderer/ (M5.4).
#ifndef RENDVK_MATERIAL_FOLIAGE_H
#define RENDVK_MATERIAL_FOLIAGE_H

#include "Blocks.h"
#include "Material.h"

namespace rendvk {
namespace material {
namespace foliage {

struct Desc
{
    const char* name = nullptr;  // for logs; may be null

    gfx::Texture baseColour;
    gfx::Texture normal;
    gfx::Texture orm;           // occlusion and roughness in red and green; blue is not read
    gfx::Texture transmission;  // a mask in red, times the strength

    float baseColourFactor[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // linear RGB, alpha
    float transmissionColour[3] = {1.0f, 1.0f, 1.0f};      // linear RGB, at most 1, times the base colour
    float transmissionStrength = 0.4f;                     // 0..1
    float roughness[2] = {0.6f, 0.6f};                     // at ORM green 0 and 1
    float specularOcclusion = 1.0f;                        // 0..1, 1 for none
    float occlusionStrength = 1.0f;
    float vertexOcclusionStrength = 1.0f;
    float normalScale = 1.0f;
    float alphaCutoff = 0.5f;  // AlphaMode::cutout
    // The geometry's normals point out of the plant's volume (a crown's, from its centre) rather
    // than off each card: both faces of a card take the vertex normal as it is for the diffuse
    // terms and the transmission, and the card's face as seen, bent by the normal map, for the
    // reflection (Shaders/foliage.slang).
    bool volumeNormals = false;

    // Texture coordinates: the set the geometry provides (0 to 7) and its transform, uv * xy + zw.
    uint8_t texcoordSet = 0;
    float uvTransform[4] = {1.0f, 1.0f, 0.0f, 0.0f};

    // Linear filtering, wrapping, anisotropic, with the detail bias (M6.4).
    gfx::SamplerDesc sampler = defaultSampler();
    State state = defaultState();

    static gfx::SamplerDesc defaultSampler()
    {
        gfx::SamplerDesc s;
        s.maxAnisotropy = 8;
        s.detailBias = true;
        return s;
    }
    // Cut out and two-sided.
    static State defaultState()
    {
        State s;
        s.alpha = AlphaMode::cutout;
        s.twoSided = true;
        return s;
    }
};

// The model's id; registers it on the first call.
ModelId model();

// The block of `desc`, with its textures' table indices. Needs the graphics device for the
// indices and the sampler: without one every texture is absent.
gpu::FoliageSurface block(const Desc& desc);

// Creates an instance of the foliage surface (Material.h, create). A cut-out instance with a base
// colour texture queues that texture for coverage-preserving mips at its cutoff (Texture/Coverage.h).
Instance create(const Desc& desc);

// Replaces an instance's block with that of `desc`, queueing the base colour texture as create
// does. The pipeline state stays as created.
bool update(Instance instance, const Desc& desc);

} // namespace foliage
} // namespace material
} // namespace rendvk

#endif // RENDVK_MATERIAL_FOLIAGE_H
