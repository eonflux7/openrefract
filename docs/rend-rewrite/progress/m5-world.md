# M5: World complete

Goal and done condition: see [PLAN.md](../PLAN.md).

Each task has a file in [m5/](m5/) with its scope, its done condition and its notes. Status lives
only in the table below: `todo`, `active`, `done` or `dropped`. Tasks are listed in the order they
are worked; "After" names the tasks whose results each one builds on, as its scope states, so a
task can move as long as those come first.

## Tasks

| ID    | Task                                                    | Status | After         |
| ----- | ------------------------------------------------------- | ------ | ------------- |
| M5.1  | [World census](m5/01-world-census.md)                   | done   |               |
| M5.2  | [GPU-resident scene](m5/02-gpu-resident-scene.md)       | done   | M5.1          |
| M5.3  | [Scene walk split](m5/03-scene-walk-split.md)           | done   | M5.2          |
| M5.4  | [Foliage surface](m5/04-foliage-surface.md)             | done   | M5.1          |
| M5.5  | [Trees](m5/05-trees.md)                                 | done   | M5.3, M5.4    |
| M5.6  | [Scatter](m5/06-scatter.md)                             | done   | M5.2, M5.4    |
| M5.7  | [Ground overlay and roads](m5/07-ground-overlay.md)     | done   | M5.1          |
| M5.8  | [Clustered decals](m5/08-clustered-decals.md)           | done   | M5.1          |
| M5.9  | [GPU particles](m5/09-gpu-particles.md)                 | done   | M5.2          |
| M5.10 | [Particle import](m5/10-particle-import.md)             | done   | M5.9          |
| M5.11 | [Water](m5/11-water.md)                                 | done   | M5.1          |
| M5.12 | [Foliage levels and impostors](m5/12-foliage-levels.md) | done   | M5.5          |
| M5.13 | [Retail world out](m5/13-retail-world-out.md)           | done   | M5.5 to M5.12 |
| M5.14 | [Close](m5/14-close.md)                                 | done   | all           |

## Decisions

Owner decisions of 2026-11-30 (decision 10 and the changes to 2, 4 and 7 from the plan's review the
same day; decision 11 and the changes to 6, 7, 8 and 10 from the review of M5.1's census; decision 12 the
same day; decision 13 before M5.4; decision 14 before M5.6; decision 15 before M5.7; decisions 16 and 17 before M5.8; decisions 18 to 20 on 2026-12-01 before M5.10; the changes to 8 the same day, before M5.11). The full entries, dated, are in the
[README's decisions](../README.md#decisions); tasks cite them by number.

1. **Trees are placed, not generated.** Every vanilla tree is a placed object (`Object.isOvergrowth
   1`) whose collision physics uses; retail's game image only adopts them (`addStaticObjects`), and
   its density-map placement runs only in the editor. Generating trees would part the drawn trees
   from their collision. Replaces PLAN.md's "overgrowth generated on the GPU"; only the undergrowth
   is generated (decision 3).
2. **Trees are GPU-scene instances.** No vegetation system of their own: an overgrowth adapter in the
   Vulkan flavour adopts the tree objects as retail does and registers each once as an instance of
   the GPU-resident scene (decision 10), live without a touch. Its foliage material comes from the
   static import. Retail's baked tree shadow becomes the instance's visibility if M5.1 finds it still
   worth having beside M6's cascaded shadows.
3. **Undergrowth is scattered on the GPU each frame.** A native scatter system: layers of density
   textures in world space with rules (meshes, density, scale range, normal alignment, ground tint),
   generated each frame for the cells within range by a compute pass with a deterministic hash per
   cell, placed on the shared heightfield (M4 decision 8), thinned and faded with distance, culled
   and drawn indirectly. No cache unless measurements ask for one; no mesh shaders (mid-budget
   hardware includes GPUs without them).
4. **Foliage levels end in impostors.** Leaf cards are thinned with their area kept rather than
   simplified by meshoptimizer, and the last level is an octahedral impostor baked on the GPU at
   load, levels crossfaded by dithering on the GPU. The impostor level is generic: any mesh may end
   its chain with one, as a level whose part is a quad with an impostor material, drawn through the
   scene's bins like any other level; M6's draw distance reuses it. Retail's `_lod` templates stay
   unused.
5. **Roads draw into a ground overlay.** Clipmap levels around the camera hold colour, normal,
   roughness and coverage; road meshes are rendered into them from above as the camera moves, and
   the ground blends them into its inputs before lighting. The ground knows overlay layers, not
   roads, so nothing floats, sinks or fights in depth at any level of the ground.
6. **Decals are clustered.** A decal is an oriented box, optionally attached to an instance; boxes
   are binned into a froxel grid on the GPU, and a surface whose material accepts decals applies
   them to its inputs before lighting. No clipped geometry: a decal attached to an instance
   applies only to that instance's pixels, which replaces retail's clipping to the collision face.
   The froxel grid is generic; M6's clustered lights use it.
7. **Particles live on the GPU.** Native emitters (spawn, initial ranges, forces, curves as small
   tables, heightfield collision; billboard, velocity-aligned, ribbon and mesh draws) are simulated
   in compute, sorted by depth in the scene's one GPU sort of blended draws (decision 10), so they
   interleave with transparent meshes, and drawn premultiplied so additive and blended particles
   share one stream; lit by the sun and the ambient with the sun's visibility at the particle (the
   terrain's baked shadow now, M6's cascades later), softened against depth (M6's clustered lights
   are looked up on the froxel grid). Particles collide with the depth buffer and with a plane the
   owner may set, and may be held to a plane's height (the water surface). The engine's queries are answered from the emitters' CPU
   state, never by reading the GPU back. The retail import converts the templates; an adapter
   implements `IParticleSystemManager`.
8. **Water is a surface material.** Its waves come from an FFT ocean spectrum in compute (a few
   small cascades), which gives the slopes, the roughness and the foam; one simulation per level,
   its wind from `Water.con`, with each body weighting the cascades (the sea all of them, a pool
   only the smallest, so it never shows the sea's long waves). No wind, fetch or flow per body. The
   surface stays flat, as the game's is (swimming, boats, particles held to the surface), and
   horizontal; moving it waits for a hull mask under vehicles. Slope variance lost to filtering
   becomes roughness, so distant water does not sparkle. It is shaded by the shared light model:
   the sun's highlight from the same BRDF, Fresnel from water's index (no highlight strength of its
   own), with the sun's visibility; Fresnel against the captured sky cube; absorption and scattering
   per colour channel by the length of water the view crosses, blended over the opaque scene by
   dual-source blending (the scene multiplied by a per-channel transmittance), with no copy of its
   colour and no refraction distortion (the depth is read in place, bound read-only while water
   tests against it). The shore's depth is the surface's height minus the bed's, rebuilt from that
   depth, so any bed counts, not only the terrain. The air hook has a transmittance form for it, so
   M6's fog changes no interface. An optional infinite plane (a sea level) is drawn out to the view's range, ending there as
   the terrain does.
   Water draws in its own pass between the opaque scene and the sorted blended draws (decision 10),
   not in the sort, since a sea covering half the screen cannot be sorted by its centre; it is a
   bin of the GPU scene that only this pass draws. After shading, the same geometry is drawn again
   writing depth only, so particles and transparent meshes test against the water like an opaque
   surface; particle depth collisions ignore points at the published water heights. Until M6's screen-space
   reflections the water reflects the sky cube only (a lake does not show its hills); no planar
   reflection. The retail import converts the water statics and the terrain object's water
   settings; `Water.con` has no spectrum, so its scroll becomes the wind and its colours the
   absorption and scattering, its specular is dropped, and the tuning is new.
9. **Weather is out of scope.** Storms, lightning and rain are not ported; their pass stays logged
   and skipped. Rain cannot be reached in 1.50 anyway (`Rain/RainManager.h`).
10. **The scene is GPU-resident.** The CPU hands the scene changes only: instances added, removed,
    moved, shown or hidden, and their per-instance parameters (fade and draw distances, opacity,
    flags). Instances stay live until hidden or removed, with no touch per frame; what the engine's
    walk still decides each frame is handed over as changes. The GPU decides each frame what draws:
    view and distance culling, the fade, the level and its crossfade, and the draws are compacted
    into bins whose space is an upper bound kept with the scene's changes, so the CPU does no per-frame
    work for them. Producers on the GPU (the scatter,
    mesh particles) write ranges of a transient instance stream read by the same culling, levels,
    bins and shading. Blended draws, transparent mesh parts and particles alike, are sorted by depth
    in one GPU sort and drawn in that order by one pipeline that picks the material model per draw.
    Culling takes a list of views, so M6's shadow cascades
    reuse it. Per-cluster culling, a visibility buffer and occlusion stay M6's, decided with its
    two-phase occlusion. A depth prepass for cut-out surfaces comes with the scene (M5.1 measured
    7 to 17 shaded fragments per covered pixel in grass).
11. **The scene's changes come from the objects, and culling is by projected size.** The engine's
    walk visits only what is in the camera's frustum, so it is not the source of the scene's
    changes: the adapter hands over each object's transform, joints, level and flags whether it is
    in view or not, and the hidden flag comes from the engine's flags and the object tree only, never
    from the walk having skipped an object. Each instance carries a cull size (a projected size)
    rather than a draw distance; each view gives its zoom and far plane, so zoom and shadow views
    cull correctly. The retail adapter converts retail's screen-coverage threshold and the
    overgrowth's view distance into it. The fade is stateless (a dithered band); retail's
    rate-limited fade is dropped.
12. **Fog is M6's; M5 leaves its hooks.** The fog model, the conversion of retail's fog and view
    distance, and a draw range set by the haze are decided and tuned in M6 with the physical sky.
    M5 leaves two hooks so M6 changes no interface: every native forward surface calls one air
    function on its lit colour (blended draws in premultiplied form), which returns its input
    unchanged until M6; and each view carries a range, set from retail's far plane until M6
    derives it from the fog. M5's maps draw without fog until then, and M5.12's crossfade is tuned
    without the haze that would hide some of its pops; M6 may loosen it.
13. **Foliage is lit through, swayed by the geometry and kept covered by its mips.** The foliage
    surface transmits light diffusely: the back face takes the sun and the sky's far side as a
    Lambert term times the transmission colour and strength, taken from what is reflected so a leaf
    never returns more than it receives; the block keeps a slot for a forward-scattering lobe M6 may
    turn on. Cut-out textures get coverage-preserving alpha mips on the GPU where they load: each
    mip's alpha is scaled to keep the top level's coverage at the material's threshold and its BC3
    alpha blocks re-encoded, matched to the threshold by a queue since images often arrive after
    their materials (a texture's first threshold wins). The wind bends vertices in the shared
    vertex pull (`meshVertex`), so every pass that draws a mesh (scene, cut-out prepass, M6's
    shadow views, motion vectors) sways alike: an optional per-vertex wind weight in the geometry,
    absent by default, filled by the import (trees from the height, retail's (R + y)²; grass from
    `Undergrowth.dat`), beside an optional per-vertex occlusion. The model has two layers, the whole
    plant bending about its base with its length kept and a small fast flutter, under a global
    direction and strength and a gust field moving with the wind, computed in the shader; each
    instance's phase is a hash of its id. The frame constants carry this frame's wind and the
    last's for the motion vectors. The wind is native settings only: retail's `WindManager` is not
    read (M5.10 may bring it in for the particles that react to wind).
14. **The scatter's shape.** A transient stream lists the mesh variants its writer may write, and
    each bin's space is its capacity times the most parts any of them puts there, so one stream
    carries every ground-cover type. An instance carries a tint (a linear RGB multiplier on its
    base colour); the scatter writes the ground's macro colour at the root into it, scaled by each
    type's ground tint, and the ground's baked sun and sky into its visibility, so no material knows
    the terrain. Each scattered instance gets its own cull distance from its hash, spread over the
    range's fade zone, and the scene's narrow dithered fade does the rest: plants thin one by one,
    stable as the camera moves, with no fade code of the scatter's own. Generation covers the
    cells within the range in every direction (M6's shadow views) and, inside the view's frustum,
    out to the range times the square root of the zoom, which costs about what an unzoomed view
    does. The import gives the retail meshes up normals (turned onto the ground by the instance)
    with the foliage surface's volume normals, and bakes `Skew` into the mesh.
15. **The overlay is one clipmap of uniform levels.** 1024² levels from 2 cm a texel, each twice
    the previous one's texel, as many as reach past the view's range (8 for retail's ranges, out to
    about 1.3 km, 64 MB); no separate whole-terrain level. A 0.5 m coarse level would cost 128 MB on
    a 2048 m map and is finer than distant pixels need, and the outer levels of a clipmap scroll
    rarely, so they serve as the coarse level would. M6 adds levels if its draw distance needs them.
    Replaces M5.1's 4 cm, 5 levels and the coarse level (the overlay's target becomes 64 MB).
16. **The froxel grid is tile and slice bitmasks.** Each frame the live boxes are culled and
    compacted into a list in age order (decals: oldest first, so newer ones blend over older); each
    screen tile (32 x 18) and each depth slice (48) holds a bit per item of the list, and a pixel
    ANDs its tile's and its slice's words and walks the set bits. For one item that is exactly the
    cells its screen box covers, as a list per cell binned by bounds would be, without overflow, in
    a stable order, and in under 200 KB instead of M5.1's 3.5 MB. M6's lights use the same grid.
    An attached decal keeps its box in its instance's (or a joint's) space, placed on the GPU from
    the scene's transforms, so a moving owner costs the CPU nothing; world decals apply only to
    instances that take them (the ground and the statics), not to what drives through them.
17. **Particles live in rings and are lit per corner.** Each emitter instance reserves a ring of the
    particle pool sized from its settings (most spawns times longest life); the CPU counts each
    frame's spawns (rate, bursts, distance moved) and the GPU fills them from a hash, so the CPU
    knows alive and finished exactly with no readback, and ribbons read their neighbours in spawn
    order. Particles are lit in the vertex stage at each corner, with the corner's normal bent
    outward by the emitter's volume factor (a rounded look at a flat card's cost; M6's clustered
    lights join the same step). Each particle (and ribbon segment) is a key of the one blended sort;
    neighbouring particle records after the sort are drawn as one draw.
18. **An adapter replaces retail's particle manager.** In the Vulkan build the adapter registers its
    own `IParticleSystemManager` and one instance class answering every slot the engine calls, over
    native emitter instances; retail's manager, instances, pools and CPU simulation do not run.
    Retail's template classes stay as the import's input (the engine creates and fills them), and
    their texture loading into the stand-in's atlas is skipped: the import loads each texture by name.
19. **Systems that emit systems are carriers on the CPU.** A type-3 template's particles (43
    templates, three records at most in the firefight) are moved by the adapter with a small step of
    its own (gravity, drag, the owner's plane), each owning a native instance of its child template
    that it moves, so the child spawns along its path. No native sub-emitters.
20. **The native particles take what the retail effects need, as general features.** Quadratic drag
    beside the linear one; a prewarm; a speed curve over the emitter's duration, applied per new
    particle; an instance time scale; a velocity the owner may give instead of the move over the
    frame; sphere radii per axis, a disc with an inner radius and an arc, and an outward direction
    from the shape's centre or axis; and a quad pivot. Retail's pool pressure, distance tiers, near
    culling, alpha cull, draw order, plane history, per-axis cone (one cone of the larger angle), the
    rotation graph's hold on the flipbook, emission stopping when unseen, and the trails' texture
    scroll are not converted; the effects-quality gate on start stays.

## Summary

M5 is done. Everything visible in a map draws, except weather. The trees are the level's placed
objects, adopted as retail adopts them and drawn as GPU-scene instances with the foliage surface,
their far levels thinned leaf cards ending in octahedral impostors baked on the GPU at load. The
undergrowth is scattered on the GPU each frame from density layers. Roads draw into a clipmap overlay
the ground blends before lighting; decals are oriented boxes binned into a froxel grid and applied by
the surfaces they cover; particles are simulated, sorted and drawn on the GPU, the vanilla effects
converted from retail's templates; water is one FFT simulation per level under a surface of its own.
All of it goes through the native materials and the GPU-resident scene: the CPU hands it changes,
the GPU culls, picks levels, sorts the blended draws and adds the scatter's instances. Retail's draw
units for these systems are out of the Vulkan build (M5.13). The three maps fly over, walk at eye
height and fight validation-clean with synchronization validation, and a reload leaves no level
resource behind (M5.14).

What was learned and what it changes:

- **The GPU scene carries the world.** Making the scene GPU-resident first (M5.2) let every later
  system add to it rather than walk beside it: trees as instances, scattered plants as a transient
  stream, impostors as a level, particles in its sort. The renderer's CPU frame is 0.5 to 0.8 ms at the
  median and the scene walk no longer grows with the static instances (M5.3).
- **Surfaces own their inputs.** Roads and decals change the ground's and the meshes' inputs before
  lighting instead of drawing over them, so nothing floats or fights in depth; the cost lands in the
  surfaces that read them, the ground's draw above all.
- **GPU cost.** The median frame's GPU time is 2.0 to 2.5 ms on the fly-overs and 3.5 ms in the
  firefight at 1280x800 on an RTX 2060, about 2.2 to 2.7 times M4.7's. The ground's draw is the
  largest part (0.8 to 1.9 ms); the new passes outside the scene add about 0.3 ms. Recorded for M6's
  frame budget, not optimised.
- **Memory.** About 110 to 120 MB itemised besides the terrain, within every target; the overlay's 64 MB on
  the 2 km maps is the largest, and the impostors' 31.5 MB is the closest to its target.
- **Levels that pay later.** The foliage levels and impostors halve FuShe Pass's tree triangles but
  save no GPU time at today's view distance; they are for M6's draw distance and shadow views.
- **Still missing**, all planned: shadow maps and cascades, the per-object point lights, fog, glows,
  the sun flare and post-production (M6); weather (not planned). The one-off long CPU frames are
  outside the renderer and stay with M6's frame budget.

## Notes

Milestone-wide notes. Each task's notes are in its own file.

### 2026-11-30 — M5 plan

Starting points, from M3, M4 and a first read (nothing run yet; M5.1 checks it):

- The world half skips, each logged once: `OverGrowth::render`, `UndergrowthSystem::render`, the
  roads (and empties the compiled-road queue), `DecalManager`, `ParticleSystemManager::onPathDraw`,
  the water queue, weather and rain, and the first-person particles
  (`Scene/BF2RenderWorld.inc`). Their skip tags still name the old milestone numbers; they are
  retagged when the code is next changed. The fog passes, the additive glows, the sun flare and
  post-production stay M6's.
- Water and road materials on static meshes are logged once and not drawn (M3.5); the terrain
  object keeps the water's settings and the colours the roads and undergrowth read (M4.6).
- The undergrowth's load reads per-patch records of `terraindata.raw` through the terrain adapter
  (M4.6); its scatter takes the world-space textures instead (M4 decision 8).
- The adapter's overgrowth and undergrowth occlusion queries (`+0x38`, `+0x3C`) answer "not
  occluded" (M3.7); M5.5 and M5.6 find out whether anything still asks.
- The scene is CPU-planned: each live instance is touched every frame, the CPU sums each bin's
  capacity and sorts and records the transparent draws, and only the CPU writes instances. M5's
  scale and its GPU producers need it GPU-resident first (decision 10, M5.2).
- Retail sizes, for scale: overgrowth about 5k lines, undergrowth 4k, roads 5k, decals 4k, particles
  about 13k.

### 2026-11-30 — M5.1 review

The census against the plan. Kept: the flat cull pass, the cut-out prepass (now built, not
conditional), `OvergrowthShadowmap.raw` as instance visibility, particle queries from CPU state, the
capacities and the 190 MB budget. Changed (decision 11, amended 6 to 8 and 10; the task files say
how):

- M5.2 takes changes from the objects, not the walk: the walk is frustum-bound, so it would leave
  out-of-view objects stale for M6's shadow views and mistake "not walked" for hidden. Culling is by
  projected size per view, with retail's threshold converted; the fade is stateless.
- M5.4: tree sway weights from height alone; the leaf occlusion is imported per vertex.
- M5.12 is justified by M6's draw distance and shadows rather than M5's tree load (about 1,440 trees
  in range at most); it starts from M5.5's measured cost and may move after M5.11.
- M5.6: the import converts retail's lattice into a plain density.
- M5.7: a coarse whole-terrain level under the clipmap, so roads reach beyond it.
- M5.8: decals filter by owner instead of face clipping; the drawn-last-frame test reads the GPU
  visibility bits.
- M5.9: depth-buffer and plane collision, held to a plane's height, the sun's visibility.
- M5.11: no depth copy; the colour copy at half resolution unless that shows.
- Fog stays M6's (decision 12); M5.2 adds the air hook and the view's range, and every new surface
  calls the hook.

### 2026-11-30 — foliage levels after water

M5.5's trees cost 0.04 / 0.26 / 0.06 ms of the scene pass at the median (Dalian, FuShe, Karkand),
so the foliage levels and impostors, which pay for M6's draw distance and shadow views, move after
water, as their scope allowed. The tasks are renumbered in work order: scatter, ground overlay,
decals, particles, particle import and water become M5.6 to M5.11, foliage levels M5.12; the
earlier notes and the census use the new numbers.

### 2026-12-01 — FFT water

Decision 8 amended: the water shader is new either way, so its waves come from an FFT spectrum
instead of retail's scrolling normal maps, which tile visibly on a sea the size of Wake Island's.
Displacement stays small and cosmetic because swimming, boats and the 34 particle templates held to
the surface all use the flat plane; full-height waves would put boats through crests and foam in
the air. Normal filtering into roughness and depth-based colour come with it. The FFT is about
0.1 ms of compute at two or three 128² cascades by estimate; M5.11 measures it.

Also settled: water draws in its own pass before the sorted blended draws, then stamps its depth in
a depth-only draw of the same geometry, since a sea covering half the screen cannot be
sorted against particles by its centre. Transparent meshes under the water do not show in its
refraction, which is rare in the content. Reflections stay sky-cube only until M6; a planar
reflection of the ground would be a second ground pass per view for a few lakes.

Amended the same day: no displacement. Boats float on the flat plane and nothing masks the water
inside their hulls, so even 0.3 m crests would show water in a boat; the gain over the normals is
small at the game's camera heights; and flat water keeps the sea's few triangles, the statics
unchanged and the depth stamp trivial. Displacement comes back only with a hull mask (M6 or later).
Rivers get a flow direction and speed per body, so the spectrum moves downstream.

Amended again: the aim is a better retail look, not new per-body tuning. One FFT simulation per
level, its wind from `Water.con`; each body scales only its normal strength, set by the import from
its size. The wind, fetch and flow per body, the shared-simulation matching and the river flow are
dropped; rivers move with the level's waves, as retail's scroll does. The live cascades stay
(about 0.1 ms by estimate, measured in M5.11), with the foam where waves fold.

Also amended: no copy of the opaque colour and no refraction distortion. The water blends its
depth-based colour and opacity over the scene, reading the depth in place; that keeps the look of
clear shallows and dark deep water without the 12 to 44 MB copy (census budget) or its pass, and
the bending is hard to see at the game's camera heights. M6 adds refraction if the water looks flat.
Transparent meshes under the water fail its depth stamp and do not show through; rare in the content.

### 2026-12-01 — water review

Decision 8 amended after a review of M5.11 against the native approach:

- Absorption is per colour channel: one opacity cannot make shallows clear and deep water blue, so
  the water blends by dual-source blending, the scene multiplied by a per-channel transmittance,
  still with no colour copy. The air hook gets a transmittance form now so M6's fog changes no
  interface.
- The highlight is the shared BRDF's, its strength from Fresnel; retail's specular colour and power
  are not imported. The water takes the sun's visibility, so a lake in a hill's shadow has no
  highlight.
- The shore's depth is rebuilt from the scene depth the shading reads (the surface's height minus
  the bed's), not from the heightfield, which misses pools, piers, rocks and hulls.
- Particle depth collisions read the world's final depth of the frame before, water stamp
  included; they ignore points at the published water heights, so debris does not bounce on the
  water (no stencil: the depth is D32F).
- Bodies weight the cascades rather than scale one normal strength, so a pool does not show the
  sea's long waves; still one simulation.
- The sea plane ends at the view's range as the terrain does; the abrupt end is accepted (owner's
  ruling), not drawn to the horizon.
- Water is a bin of the GPU scene drawn only by its pass; surfaces are horizontal, which is what
  makes the unsorted, depth-less shading correct; from below the surface is not drawn.

The water's memory target becomes about 1 MB (the cascades), replacing the census's 48 MB for the
copies; with the overlay's 64 MB (decision 15), M5's targets come to about 160 MB.

### 2026-12-01 — plastic look: horizon occlusion and foliage reflection

Owner report: leaves, terrain and meshes look like plastic where the sky reflects on them. Two
shading fixes, measured on `trees.txt` against the build before them:

- Horizon occlusion (Russell): the environment's specular fades where the normal map bends the
  reflection below the geometric surface. Correct for every normal-mapped model, but it barely
  changes the terrain (mean pixel change under 1/255): the terrain's sheen is the reflection
  above its horizon.
- Foliage with volume normals takes its diffuse terms and transmission about the volume normal and
  its reflection about the card's face with its normal map, replacing the halfway lean: the crown
  no longer reflects the sky and sun as one smooth ball (close-up mean change 15/255, the leaves
  less grey).

Measured for what is left: with the terrain's F0 at 0 (an experiment, not kept) the ground's
blue-grey sheen goes and the grass turns green (mean change about 6/255 in every view). The
dielectric reflection of 0.04 is about a tenth of the dark ground's light, white, from the bright
sky. Decision 11's tables set only roughness, so nothing lowers it; a change of decision 11 for
specular strength is to decide.

### 2026-12-01 — specular occlusion and retail's gloss as a smoothness mask

Decision 11 amended (owner's ruling, after the note above). Retail's gloss is a smoothness mask,
read wherever retail reads it: statics take the detail map's alpha, or StaticGloss (0.1) without
one, with an alpha test, or where the detail map's format has no alpha (RaShaderSTM.fx); bundled
meshes take the colour map's alpha (`colormapgloss`), else the normal map's, else the template's
StaticGloss (0.15 unless set; content sets up to 4 on windows, taken at most 1). The gloss moves the
roughness and a new input, specular occlusion, together between each class's values at gloss 0 and
1: a smooth surface is both glossier and less hidden by its small-scale geometry. Every class also
sets a specular occlusion (grass 0.35, leaves 0.4, fabric 0.5), and the hidden reflection is
absorbed rather than given to the diffuse.

Natively: `SurfaceInputs.specularOcclusion` in every model; the standard surface gets a mask (the
base colour's, the detail colour's or the normal map's alpha) driving roughness and specular
occlusion, replacing `roughnessFromBaseAlpha`; the foliage and retail-layers blocks gain a row.
Retail stays in the import: no native code knows gloss, StaticGloss or the class tables.

Measured: vanilla's static detail alphas are low for buildings (industry atlases 0.13 to 0.20,
the cooling tower 0.08, roads 0.08, `common_01/02` about 0.3), so retail's statics were mostly
matte; ours had a flat 0.7 strength with roughness 0.75. On Dalian 695 of 741 static material
instances take the mask once their images arrive (the format is known only then; the refresh logs
the count). The terrain loses its blue-grey sheen (mean change about 5/255 a view, the ground
greener); the zoomed plant view in `scene-views.txt` shows matte concrete and softly glossy pipes.
Not checked: the first-person weapon in daylight (the scripted spawns landed indoors).

Retail's separate, dimmer sun for statics (`staticSunColor`) is not imported: the native model has
one physical sun, and a difference in brightness would be the import's colour conversion or the
exposure to fix. M6 takes Toksvig roughness and per-material overrides (PLAN.md).

