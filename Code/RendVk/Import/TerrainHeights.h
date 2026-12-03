// rend-rewrite M4.2: the retail import of the terrain's heights, part of the retail layer (README,
// Rules).
//
// The engine's heightmap cluster (world::IHeightmapCluster), which the level's heightdata.con fills
// for physics and AI, becomes the heightfield's regions (Heightfield/Heightfield.h), so the drawn
// ground is the ground physics uses:
//
// - the primary heightmap, sector (0, 0), at its full resolution: priority 1;
// - the ring of secondary heightmaps around it merged into one coarse region over the whole
//   cluster: priority 0. Neighbouring tiles each hold their shared edge's samples and may disagree;
//   the merged grid takes the sample of the tile physics reads at that point (a point on a boundary
//   belongs to the sector after it), except on the primary's edges, where it takes the primary's
//   heights (the finer side's, decision 4). Under the primary, where the ring has no tile, it holds
//   the primary's samples at the ring's spacing.
//
// Every grid square of every tile splits along the diagonal from (x + 1, z) to (x, z + 1)
// (Heightmap::getHeightInLocalCoords), which both regions state. The heights are copied when the
// terrain loads, when the cluster is complete; nothing the engine owns is freed or changed.
//
// BF2_REND_VK_HEIGHTFIELD_CHECK=1 queries the regions on the GPU, once after the load, at every
// sample and at random points, and compares the heights with the cluster's getHeightInWorldCoords;
// the log line gives the largest differences away from the tiles' seams and at them. Design:
// docs/subsystems/renderer/ (M4.2).
#ifndef RENDVK_IMPORT_TERRAIN_HEIGHTS_H
#define RENDVK_IMPORT_TERRAIN_HEIGHTS_H

namespace rendvk {
namespace retail {

// The regions' indices in the heightfield: the primary first, then the ring (absent when the ring
// is left out).
constexpr unsigned kPrimaryRegion = 0;
constexpr unsigned kRingRegion = 1;

// Copies the cluster's heights into the heightfield. Called when the terrain has loaded.
void terrainHeightsLoaded();

// Empties the heightfield. Called when the terrain is destroyed.
void terrainHeightsRelease();

} // namespace retail
} // namespace rendvk

#endif // RENDVK_IMPORT_TERRAIN_HEIGHTS_H
