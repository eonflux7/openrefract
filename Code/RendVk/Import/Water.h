// rend-rewrite M5.11: the retail import of water, part of the retail layer (README, Rules).
//
// Retail's water is the terrain's (its sea at the heightmap cluster's sea-water level, drawn by
// Terrain::drawWater) and the static meshes under objects/water/ (StaticMeshTemplate::m_isWater:
// flat planes for lakes, rivers and pools), all drawn with scrolling normal maps and the colours
// Water.con sets on the terrain. Here they become the native water (Water/Water.h):
//
// - The terrain's water settings (renderer.waterScroll, waterAnimSpeed, waterColor) are converted
//   each time they change (terrainWater, from the terrain's per-frame step). Water.con has no
//   spectrum: the scroll's direction is the wind's and its length, with the animation speed, sets
//   the wind's speed. The colour is what deep water looks like: each channel's share of the light
//   deep water sends back (the colour made linear) sets the scattering's share of the extinction,
//   and the darker a channel, the faster it is absorbed, so shallow water takes the same hue. The
//   clarity is one value for every level. The specular colour and power, the normal map and the
//   fog are not used (the highlight is physical; the fog is the underwater look, not handled).
// - The sea is a water::setSea plane at the sea-water level, with a surface of the open sea (every
//   cascade), wherever the terrain draws its water.
// - A water static's materials are water surfaces (waterSurface) with the cascade weights for the
//   body's size: the square root of its first geom's lod-0 area seen from above (StaticTemplate::
//   waterSize), so a pool leaves out the sea's long waves; each placed one publishes its height
//   (StaticInstance::waterBody).
// Design: docs/subsystems/renderer/ (M5.11, M5 decision 8).
#ifndef RENDVK_IMPORT_WATER_H
#define RENDVK_IMPORT_WATER_H

#include "../Water/Water.h"

#include <cstdint>

namespace rendvk {
namespace retail {

// The terrain's water settings as Water.con leaves them.
struct TerrainWater
{
    float colour[3] = {0.0f, 0.0f, 0.0f};  // renderer.waterColor, display values
    float scroll[2] = {0.0f, 0.0f};        // renderer.waterScroll, texture coordinates per second
    float animationSpeed = 0.0f;           // renderer.waterAnimSpeed
};

// Converts the settings when they differ from the last ones: the waves' wind (water::set) and the
// surfaces' light; the sea's surface and every water static's follow. Then places the sea at
// `seaLevel` when `sea` is true, else removes it. Called each frame by the terrain.
void terrainWater(const TerrainWater& settings, bool sea, float seaLevel);

// The surface of a body `size` metres across (0: the open sea), from the settings converted last.
water::Desc waterSurface(float size, const char* name);

// Changes each time the converted settings change, for the imports that keep water surfaces.
uint32_t waterGeneration();

// Destroys the sea's surface and forgets the settings (a level's unload); the next terrainWater
// converts them again.
void waterRelease();

} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_WATER_H
