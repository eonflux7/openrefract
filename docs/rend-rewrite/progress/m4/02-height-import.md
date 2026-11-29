# M4.2 Height import

Status: see the [index](../m4-terrain.md). After M4.1.

## Scope

The terrain's heights and normals as native resources (decisions 1, 4, 6 and 8).

- The native terrain takes a list of height regions (decision 4), each a height texture with a world
  mapping (rectangle, sample spacing, height scale and offset), a priority and its grid squares'
  triangle split (M4.1 gives the cluster's). Any number works,
  one included. It knows nothing of the cluster or of retail's files.
- The retail layer gives two regions when the level loads: the primary from
  `world::IHeightmapCluster` (decision 1), and the ring merged into one coarse region over the whole
  terrain, from the cluster or from its files if M4.1 finds the cluster does not hold it. It takes
  the heights as the cluster stores them, at their full resolution, and frees nothing the engine owns.
  The coarse region is one rectangle, so its texture needs heights under the primary too; the import
  fills them by downsampling the primary (M4.1), which keeps the coarse region a valid ground for its
  min/max pyramid and any sampler that reads it.
- The ring's inner edge keeps the cluster's step (up to 147 m in the ring's first cell, M4.1),
  whatever retail draws there: the drawn ground is the ground physics uses (decision 1), aircraft
  fly over the ring, and only a change to the client's physics ground, which would part it from
  retail servers', could remove the step from both. A step that looks wrong is the level data's to
  fix, not the renderer's. `tools/rendvk/terrain_census.py` reads the retail ring's drawn heights
  (the surrounding patches' heights in `terraindata.raw`) and compares them with the cluster's ring
  at the inner edge on every level, so the notes record where the drawn ground now differs from
  retail's look.
- A compute pass makes a normal texture from each height texture at load, matching the cluster's
  interpolation where the near field must agree with physics. It takes a rectangle, so it can be run
  again over a changed area later (an editor, deformation) at no cost now.
- Both are bindless, made and destroyed with the level, and their mapping is documented in the README
  for M5's samplers.
- Nothing draws from them yet. A debug view (a flag) shows them so the import can be checked.

## Done when

On the M3.13 maps the textures load and unload with the level (a reload leaves none behind),
validation-clean, and a check of sample points against `getHeightInWorldCoords` agrees within the
height texture's precision.

## Notes

### 2026-11-29 — done

The heightfield (README, Heightfield): `Heightfield/{Heightfield.h,Heightfield.cpp,Blocks.h}`,
`Shaders/heightfield.slang` and `heightfieldpasses.slang`; the cluster's import in
`Import/TerrainHeights.{h,cpp}`, called from the terrain surface's import's load and release, so no new
hook in a shared file but the heightfield's header in `BF2Render.cpp` for the debug view.

Choices made on the way, none of which changes M4's decisions:

- **Storage textures in the graphics layer.** A compute pass could write buffers but not textures,
  and the normals (and M4.4's min/max pyramid) are textures. The table gained a storage binding, one
  entry per mip, written without a declared format; a storage texture rests in the general layout
  (README, Graphics layer). The device's start-up check covers it. Also `r16Unorm`, the heights'
  format.
- **Formats.** Heights `r16Unorm` with a scale and offset per region: the primary's 16-bit samples
  exactly, the ring's 8-bit ones times 256 exactly. Normals `rg16Float` (x and z, y rebuilt), 4 bytes
  a sample, not M4.1's 2: an 8-bit normal steps by about half a degree, which bands the sun's light on
  gentle slopes, and the two regions' normals cost 6.3 MB on a 2048 m level (heights and normals 9.4
  MB, logged), inside the 64 MB.
- **Normals** are the area-weighted sums of the face normals of the grid triangles meeting at a
  sample, under the region's split, so they belong to the ground physics uses. Physics' own normal
  query (`getNormalInLocalCoords`) gives the flat normal of the triangle under a point; a per-sample
  sum of the same triangles is the smooth version of it, for shading.
- **The query.** The check evaluates the regions on the GPU through `heightfield.slang` itself
  (`heightfield::query`), so it tests the table, the textures, the region choice and the split's
  interpolation that M4.5 will use, not a CPU copy of them. Its compute module writes its results
  through a writable alias of the buffer binding, for which Slang's binding-overlap warning is off in
  that module alone (`BF2_REND_VK_WRITABLE_BUFFERS`).
- **Seams in the coarse region.** Where two ring tiles disagree on their shared edge, the merged
  grid takes the sample physics reads at that point (the sector after the boundary); within the last
  cell before such a boundary physics interpolates towards the other tile's edge sample, so the
  coarse region strays there by up to the seam's step (under 9 m on 19 levels, M4.1).

**Runs** (Linux, validation on, debug build): Dalian Plant `reload.txt` with the check and the debug
view: 0 validation errors over 6,027 presents, `2 regions released` at the disconnect and again at the
quit, the same check on both loads. FuShe Pass, the same flags over a scratch script of hills, a
ground view and the primary's edges: 0 validation errors over 3,946 presents; and `fushe-flyover.txt`
with the debug view: 0 over 6,493, its captures as M3.13's with the grid lying on the ground (the
cliff and the yard at the `ground` view). Strike at Karkand (1024 m sectors: a 513 primary, the ring
at 4 m, merged 769 by 769), `karkand-flyover.txt` with both flags: 0 over 6,356. The D3D9 flavour
builds.

The check, after each load:

| Level        | primary (1,068,430 points) | ring (691,417 points) | seams (13,016 points) |
| ------------ | -------------------------- | --------------------- | --------------------- |
| Dalian Plant | 0.0001 m                   | 0.0005 m              | 0.98 m                |
| FuShe Pass   | 0.0001 m                   | 0.0006 m              | 8.02 m                |
| Karkand      | 0.0000 m (282,976 points)  | 0.0004 m (691,414)    | 1.17 m (11,014)       |

The primary agrees to float rounding, the ring within its unit (0.0064 m, so 3.2 mm at most). The
seams' differences are the cluster's own steps between tiles: the largest are at the primary's edge
(x = ±1024), where the coarse region takes the primary's heights and physics the ring tile's.

**Retail's drawn ring** (`terrain_census.py`, which now parses `terraindata.raw` through to the
surrounding patches and places their vertices as `SurroundingPatch::setupPlacement` does), on every
level:

- Away from its inner edge it is the cluster's ring: p99 0.00 m on 15 levels and at most 0.78 m
  (Midnight Sun); the rare larger differences (Blue Pearl 121 m, Taraba Quarry 38 m) lie on seams
  between ring tiles, where the comparison takes the tile that disagrees most.
- Its outermost row (the cluster's edge, 1.5 sectors out) is drawn at height 0 on every level: a
  skirt down to the sea floor. The native coarse region keeps the cluster's heights there; the far
  edge is M6's (decision 9).
- At its inner edge it follows neither side exactly. It equals the primary on Dalian Plant, Dragon
  Valley, Sharqi Peninsula and Zatar Wetlands, and sits near the ring tile on Midnight Sun, Taraba
  Quarry and Blue Pearl, so retail shows the step there too, as a crack between its patches and its
  ring. Where the native ground now differs from retail's look at that edge (drawn ring against the
  primary, which the native ground takes): Midnight Sun up to 147 m (p99 122 m), Clean Sweep 162 m
  (its one spike sample, p99 10 m), Taraba Quarry 74 m (p99 64 m), Gulf of Oman 13.6 m, Blue Pearl 6.4
  m, and 5.2 m or less on the rest. The native terrain has no crack there; the ring's first cell
  takes the step.

Not checked: the levels that do not load in single player, at run time (the census covers their
files); the MSVC gates and Windows builds.
Nothing draws from the textures yet but the debug view (M4.5).
