// The engine-facing half of the ObjectDrawer: the grid queries that fill its two object sets, the
// visual update on their members, the per-object call that pushes transforms, and the ECCore event
// that switches the visual update to alternate frames. Shared by the ObjectDrawer (ObjectDrawer.cpp)
// and the Vulkan renderer's engine adapter, which replaces it (Code/RendVk/Adapter/).
// Path: [INFERRED] split out of ObjectDrawer.cpp, whose shipped unit holds these bodies.


#ifdef BF2_IMAGE_RENDDX9

#ifndef BF2_GEOM_OBJECTDRAWERENGINE_H
#define BF2_GEOM_OBJECTDRAWERENGINE_H

#include <vector>

namespace dice {
namespace hfe {

namespace world { class IObject; }
namespace dx9rend { class IRenderView; }

namespace geom {

typedef std::vector< ::dice::hfe::world::IObject*> ObjectDrawerSet;

// Flag-based object-grid predicate with a compatibility-safe standalone virtual interface.
// mask also supplies query flags. Keep predicate/getFlags/performCulling/predicateSurface order,
// getFlags constness, and the absence of a virtual destructor.
class ObjectDrawerFlagPredicator
{
public:
    // PE 0x101C7E90
    explicit ObjectDrawerFlagPredicator(unsigned int mask) : m_mask(mask) {}

    // Every bit of the mask must be present, not merely one of them.
    // PE 0x101C7EB0
    virtual bool predicate(world::IObject* object);
    virtual unsigned int getFlags() const       { return m_mask; }
    virtual bool performCulling(world::IObject*) { return true; }
    virtual bool predicateSurface(int)           { return true; }

private:
    unsigned int m_mask;
};

// Fills `out` (appending) with the collision objects (`collision` true, the ObjectManager's +0x40
// grid query) or the non-collision objects (+0x4C) in `frustum` that pass `predicator`. The query
// applies the ObjectManager's distance cull and fade.
void objectDrawerQueryGrid(bool collision, const void* frustum, ObjectDrawerSet& out,
                           ObjectDrawerFlagPredicator* predicator, float time);

// Updates visual transforms and decals for an object; geometry submission is the deferred pass's.
// Null objects are ignored. PE 0x100F7BE0
void objectDrawerDrawObject(world::IObject* object);

// Runs handleVisualUpdate(time, camera distance) on every member of `set` with object flag 0x1000.
// `alternateFrames` is the drawer's +0x0C byte (objectDrawerAlternateFramesEvent): while it is set,
// only every other call over all drawers runs, through one shared tick. PE 0x100F7E80
void objectDrawerVisualDistanceUpdate(unsigned char alternateFrames, dx9rend::IRenderView* view,
                                      ObjectDrawerSet& set, float time);

// The body of the drawer's ECCore handler (PE 0x100F7C70). For event id 1, reads the notification's
// payload word and stores whether it is 4 into `alternateFrames`; returns that, or id - 1 for any
// other event. The payload pointer is not guarded.
char objectDrawerAlternateFramesEvent(int id, void* data, unsigned char& alternateFrames);

// [TEMP] [CHOSEN, not recovered] [RETIRE-WHEN: RW-objectdrawer-census]
// Reports, once, what objectDrawerDrawObject saw until the first call: called at the end of the
// first draw. Remove with the census once the first-frame result is established.
void objectDrawerCensusReport();

// [TEMP] [CHOSEN, not recovered] [RETIRE-WHEN: RW-rendvk-drawer-counts]
// Per-frame counts of the engine-facing half, written while BF2_REND_DRAWER_COUNTS names a file: one
// line per deferred pass with the frame's set sizes, visual updates, transform pushes and the time in
// the visual updates and the particle update. Both flavours call objectDrawerCountsFrame at their deferred pass so their
// runs can be compared (rend-rewrite M3.7). Remove when M3.13 closes the milestone.
void objectDrawerCountsFrame(unsigned int visible, unsigned int drawn);

// The clock for the counts (milliseconds; 0 while not counting), and the time since `startMs` added
// to the frame's particle-update time. Renderer::renderFrame times its ParticleSystemManager update.
double objectDrawerCountsClockMs();
void objectDrawerCountsParticleDone(double startMs);

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // BF2_GEOM_OBJECTDRAWERENGINE_H
#endif // BF2_IMAGE_RENDDX9
