// rend-rewrite M3.10, M4.3: the retail import of the terrain's surface, part of the retail layer
// (README, Rules).
//
// Retail's terrain surface becomes the native terrain surface (Material/TerrainSurface.h): two
// instances per terrain, one for the patches and one for the surrounding ring (their variation
// terms tile differently), each with world-space maps stitched from the patches' and the ring
// patches' own (Import/TerrainMaps.h). This is the only code that knows retail's terrain textures
// and tiling:
//
// - each detail texture is a layer: its colour (and its `_normal`, `_side` and `_sideNormal`
//   companions, which vanilla does not ship), weighted by its channel of the patch's detail maps
//   (layer i: map i / 3, channel blue, green, red for i % 3 = 0, 1, 2; slice i / 3, channel i % 3 of
//   the stitched weights), top-mapped or, for a
//   plane-mapped one, triplanar; retail's detail factor of 2 in gamma space becomes a linear
//   colour factor of 2 ^ 2.2. Roughness comes from a class table on the texture's name
//   (decision 11), lower for the environment-mapped (wet) layers, whose reflection is dropped;
// - the patches' colour maps are the macro colour, their detail maps the weights (each patch's
//   layers only, normalised) and their low-detail maps the strengths; their lightmaps the baked
//   shadow (green) and occlusion (blue); the ring has its colour and strengths and no layers;
// - retail's low-detail term becomes two variation terms of the terrain's low-detail texture: the
//   top plane's blue channel by the strength map's red (at half strength where the detail layers
//   are drawn, as retail fades it), and a triplanar term (red on the top plane, green on the
//   sides) by its blue; each contrast 2.2, since retail multiplies them in gamma space;
// - the layers fade over the native default distances (decision 10 of M4; retail's followed its
//   culler's level of detail), to white and the far roughness, so into the macro colour; at low
//   terrain quality there are no layers, and the debug-hidden layer reads no weight; the triplanar
//   thresholds are retail's (0.2, 0.5, 0.2).
//
// Since M4.5 the ground (Ground/Ground.h) draws the primary height region with the patches'
// instance and the ring's region with the ring's (terrainGroundSurfaces).
//
// The maps and instances are made when the terrain first draws, after its maps' images have settled
// (most get new images in place after the load). The instances are rebuilt before a frame
// draws whenever a texture gets an image (texture::images), the terrain quality or the hidden layer
// changes, and the maps are stitched again first when one of their
// sources got a new image; both are destroyed with the terrain. Design: docs/subsystems/renderer/ (M3.10).
#ifndef RENDVK_IMPORT_TERRAIN_H
#define RENDVK_IMPORT_TERRAIN_H

#include "../Material/TerrainSurface.h"

namespace dice {
namespace hfe {
namespace geom {
class Terrain;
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

// Takes the terrain over and imports its heights; its maps and instances follow when it first draws.
// Called at the end of Terrain::load.
void terrainLoaded(const ::dice::hfe::geom::Terrain& terrain);

// The terrain's instances for the frame being drawn, rebuilt first if the textures, the terrain
// quality or the hidden layer changed; made if the terrain has none yet.
TerrainMaterials terrainMaterials(const ::dice::hfe::geom::Terrain& terrain);

// Gives the ground the terrain's instances for the frame being drawn (terrainMaterials): the
// patches' for the primary height region, the ring's for the ring (Import/TerrainHeights.h).
void terrainGroundSurfaces(const ::dice::hfe::geom::Terrain& terrain);

// The ground's inputs for what stands on it (M5.6, the scatter): the patches' stitched macro colour
// and baked lightmap, as the patches' terrain surface reads them, and retail's detail factor, what the
// terrain multiplies its macro colour by (2 in gamma space, 2 ^ 2.2 linear). The maps are absent until
// the terrain has drawn once, and change when they are stitched again; read it each frame.
struct TerrainGround
{
    material::terrain::Map colour;  // sampled through its sRGB view
    material::terrain::Map baked;
    uint8_t sunChannel = 1;  // green: the sun's visibility
    uint8_t skyChannel = 2;  // blue: the sky's
    float colourScale = 1.0f;
};
TerrainGround terrainGround();

// Destroys the terrain's instances and maps. Called when the terrain is destroyed, before its
// textures are released.
void terrainRelease(const ::dice::hfe::geom::Terrain& terrain);

} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_TERRAIN_H
