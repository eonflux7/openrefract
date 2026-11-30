// rend-rewrite M4.3: the retail import of the terrain's maps, part of the retail layer (README,
// Rules).
//
// Retail gives each patch its own maps (colour, two detail maps of layer weights, low detail,
// lightmap) and each ring patch its own colour and low-detail maps, drawn with the ring patch's
// rotation. The native terrain surface takes whole-terrain textures sampled by world position
// (Material/TerrainSurface.h, Map), so this stitches them with texture composition
// (Texture/Compose.h), a patch or a ring patch a cell:
//
// - over the patches: the macro colour, the weights (layer i is channel blue, green, red of detail
//   map i / 3, zeroed outside the patch's layers and normalised; the output's slice i / 3, channel
//   i % 3), the strengths (the low-detail maps) and the baked shadow and occlusion (the lightmaps,
//   green the sun's visibility, blue the sky's);
// - over the whole cluster, 3 by 3 cells of the primary's size: the ring's colour and strengths,
//   each ring patch turned back by its placement into world axes, the centre cell from the
//   patches' own stitched maps.
//
// The maps carry no duplicated border (M4.1), so every texel is kept. Texel k of a patch's
// colour, detail and low-detail maps is centred k + 1/2 texels into the patch, within half a texel
// of where retail draws it (the outer texel centres on the patch's edges), and texel k of a
// lightmap at k texels, where the lightmap generator put it. A patch or ring slot without a map is
// left at the map's neutral value (white; no weights).
#ifndef RENDVK_IMPORT_TERRAIN_MAPS_H
#define RENDVK_IMPORT_TERRAIN_MAPS_H

#include "../Material/TerrainSurface.h"

#include <cstdint>
#include <vector>

namespace dice {
namespace hfe {
namespace geom {
class Terrain;
} // namespace geom
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

struct TerrainMaps
{
    material::terrain::Map colour;
    material::terrain::Map weights;
    uint32_t weightSlices = 0;
    material::terrain::Map strength;
    material::terrain::Map lightmap;
    material::terrain::Map ringColour;
    material::terrain::Map ringStrength;
    std::vector<uint64_t> sources;  // the source textures stitched, in order (terrainMapSources)
};

// The textures the maps are stitched from, as handles, in a fixed order: a change means a source
// got a new image.
std::vector<uint64_t> terrainMapSources(const ::dice::hfe::geom::Terrain& terrain);

// Stitches the terrain's maps into `maps`, destroying what it held. The textures are filled before
// the next scene pass (compose::update).
void stitchTerrainMaps(const ::dice::hfe::geom::Terrain& terrain, TerrainMaps& maps);

// Destroys the stitched textures. After the instances that name them are destroyed.
void releaseTerrainMaps(TerrainMaps& maps);

} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_TERRAIN_MAPS_H
