// rend-rewrite M3.10: the retail import of the terrain's surface, part of the retail layer (README,
// Rules).
//
// Retail's terrain surface becomes the native terrain surface (Material/TerrainSurface.h): two
// instances per terrain, one for the patches and one for the surrounding ring (their variation
// terms tile differently), and a tile per patch and per ring patch. This is the only code that
// knows retail's terrain textures and tiling:
//
// - each detail texture is a layer: its colour (and its `_normal`, `_side` and `_sideNormal`
//   companions, which vanilla does not ship), weighted by its channel of the patch's detail maps
//   (layer i: map i / 3, channel blue, green, red for i % 3 = 0, 1, 2), top-mapped or, for a
//   plane-mapped one, triplanar; retail's detail factor of 2 in gamma space becomes a linear
//   colour factor of 2 ^ 2.2. Roughness comes from a class table on the texture's name
//   (decision 11), lower for the environment-mapped (wet) layers, whose reflection is dropped;
// - a patch's colour map is the macro colour, its detail maps the weight maps and its low-detail
//   map the strength map; the ring patches have no layers;
// - retail's low-detail term becomes two variation terms of the terrain's low-detail texture: the
//   top plane's blue channel by the strength map's red (at half strength where the detail layers
//   are drawn, as retail fades it), and a triplanar term (red on the top plane, green on the
//   sides) by its blue; each contrast 2.2, since retail multiplies them in gamma space;
// - the layers fade out between the culler's LOD 0 morph distances, where retail's geomorph fades
//   them, and the triplanar thresholds are retail's (0.2, 0.5, 0.2);
// - the patch's lightmap is the drawing pass's (Terrain/Terrain.h), not the material's.
//
// The instances are made when the terrain loads and rebuilt before a frame draws whenever a texture
// gets an image (texture::images) or the culler's LOD distance changes; they are destroyed with the
// terrain. Design: docs/rend-rewrite/ (M3.10).
#ifndef RENDVK_IMPORT_TERRAIN_H
#define RENDVK_IMPORT_TERRAIN_H

#include "../Material/TerrainSurface.h"

namespace dice {
namespace hfe {
namespace geom {
class Terrain;
class QuadPatch;
class SurroundingPatch;
} // namespace geom
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

struct TerrainMaterials
{
    material::Instance patches;
    material::Instance ring;
};

// Makes the terrain's instances. Called at the end of Terrain::load.
void terrainLoaded(const ::dice::hfe::geom::Terrain& terrain);

// The terrain's instances for the frame being drawn, rebuilt first if the textures or the LOD
// distance changed; made if the terrain has none yet.
TerrainMaterials terrainMaterials(const ::dice::hfe::geom::Terrain& terrain);

// The tile of a patch and of a surrounding patch.
material::terrain::Tile terrainTile(const ::dice::hfe::geom::Terrain& terrain, const ::dice::hfe::geom::QuadPatch& patch);
material::terrain::Tile terrainRingTile(const ::dice::hfe::geom::SurroundingPatch& patch);

// Destroys the terrain's instances. Called when the terrain is destroyed, before its textures are
// released.
void terrainRelease(const ::dice::hfe::geom::Terrain& terrain);

} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_TERRAIN_H
