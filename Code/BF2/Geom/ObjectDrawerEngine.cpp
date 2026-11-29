// Path:     [INFERRED] split out of Geom/ObjectDrawer.cpp (attested at RendDX9 0x1021AF98), whose
//           shipped unit holds these bodies; moved so that the Vulkan renderer's engine adapter
//           shares them (docs/rend-rewrite/, M3.7). The bodies are unchanged by the move.
// Contents: recovered from RendDX9.dll (PE, symbols stripped).

#ifdef BF2_IMAGE_RENDDX9
#include "../../RendDX9Abi/ThunkAbi.h"
#include "ObjectDrawerEngine.h"

#include "../Core/EventManager.h"
#include "../Game/Objects/IObject.h"
#include "../Game/Objects/ObjectLayoutAccess.h"
#include "../Math/Mat4.h"
#include "../RendMisc/IRenderView.h"
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
#include "../Platform/X87Compat.h"
#endif
#include "../Scene/Object/ObjectPredicator.h"
#include "../Scene/Object/ObjectManager.h"
#if !defined(_WIN32)
#include "../Math/Frustum.h"
#endif

#include <math.h>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>

#if !defined(_WIN32)
// Platform/InputScript.cpp, in the same binary: the input script's phase, for the [TEMP] counts.
extern "C" bool openbf2InputScriptPhase(char* label, unsigned long size);
#endif

namespace dice {
namespace hfe {

// PluginEntry.cpp - the host ObjectManager singleton (dword_10244AD8).
extern IBase* objectManager;

namespace geom {

bool ObjectDrawerFlagPredicator::predicate(world::IObject* object)
{
    return (m_mask & object->getFlags()) == m_mask;
}

namespace {

// [TEMP] [CHOSEN, not recovered] [RETIRE-WHEN: RW-objectdrawer-census]
// Counts rejection and missing geometry on the first drawn frame. updateGeometry only
// updates transforms; submission also requires a geometry instance.
// Remove this census and its two call sites once the first-frame result is established.

struct ObjectDrawerCensus
{
    unsigned int seen;
    unsigned int rejectedFlags;
    unsigned int withGeometry;
    unsigned int withGeometryPart;
    unsigned int nothingToDraw;
};

ObjectDrawerCensus g_objectDrawerCensus = { 0, 0, 0, 0, 0 };
bool               g_objectDrawerCensusReported = false;

// [TEMP] [CHOSEN, not recovered] [RETIRE-WHEN: RW-rendvk-drawer-counts] - see the header.
struct ObjectDrawerFrameCounts
{
    std::FILE*    file;
    bool          opened;
    unsigned long frame;
    unsigned int  visualUpdates;
    unsigned int  pushes;
    double        visualUpdateMs;
    double        particleMs;
};

ObjectDrawerFrameCounts g_objectDrawerFrameCounts = { 0, false, 0, 0, 0, 0.0, 0.0 };

bool objectDrawerCounting()
{
    ObjectDrawerFrameCounts& c = g_objectDrawerFrameCounts;
    if (!c.opened)
    {
        c.opened = true;
        if (const char* const path = std::getenv("BF2_REND_DRAWER_COUNTS"))
            if (*path)
                c.file = std::fopen(path, "w");
    }
    return c.file != 0;
}

double objectDrawerClockMs()
{
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// byte_10239638 - the alternating gate below.  [INFERRED] name.
unsigned char g_objectDrawerVisualTick = 0;

} // anonymous namespace

void objectDrawerCountsFrame(unsigned int visible, unsigned int drawn)
{
    if (!objectDrawerCounting())
        return;
    ObjectDrawerFrameCounts& c = g_objectDrawerFrameCounts;
    char phase[64] = "-";
#if !defined(_WIN32)
    openbf2InputScriptPhase(phase, sizeof(phase));
#endif
    std::fprintf(c.file, "%lu phase=%s visible=%u drawn=%u updates=%u pushes=%u updateMs=%.4f "
                 "particleMs=%.4f\n", c.frame, phase, visible, drawn, c.visualUpdates, c.pushes,
                 c.visualUpdateMs, c.particleMs);
    if (c.frame % 64 == 0)
        std::fflush(c.file);
    ++c.frame;
    c.visualUpdates = 0;
    c.pushes = 0;
    c.visualUpdateMs = 0.0;
    c.particleMs = 0.0;
}

double objectDrawerCountsClockMs()
{
    return objectDrawerCounting() ? objectDrawerClockMs() : 0.0;
}

void objectDrawerCountsParticleDone(double startMs)
{
    if (objectDrawerCounting())
        g_objectDrawerFrameCounts.particleMs += objectDrawerClockMs() - startMs;
}

void objectDrawerCensusReport()
{
    if (g_objectDrawerCensusReported)
        return;
    g_objectDrawerCensusReported = true;

    const ObjectDrawerCensus& c = g_objectDrawerCensus;
    std::fprintf(stderr,
                 "[CENSUS] ObjectDrawer first frame: %u seen, %u rejected by flags, "
                 "%u WITH geometry, %u with getGeometryPart>0, %u with NOTHING to draw\n",
                 c.seen, c.rejectedFlags, c.withGeometry, c.withGeometryPart, c.nothingToDraw);
    std::fflush(stderr);
}

// Updates visual transforms and decals for an object; geometry submission runs in the deferred pass.
// Null objects are ignored. Typed calls preserve platform-specific virtual ordering.
// PE 0x100F7BE0
void objectDrawerDrawObject(world::IObject* object)
{
    if (!object)
        return;

    ++g_objectDrawerCensus.seen;                               // [TEMP] census

    const unsigned int flags = object->getFlags();
    if ((flags & world::IObject::OFIsDisabled) != 0 || (flags & world::IObject::OFIsVisible) == 0)
    {
        ++g_objectDrawerCensus.rejectedFlags;                  // [TEMP] census
        return;
    }

    if (void* const decal = object->getDecalObject())            // PE +0xD8
    {
        typedef void (__thiscall* DecalFn)(void*, int);
        void** const vtbl = *reinterpret_cast<void***>(decal);
        reinterpret_cast<DecalFn>(vtbl[0x0C / 4])(decal, 1);
    }

    if (world::object_detail::LayoutAccess::geometry(object))
    {
        ++g_objectDrawerCensus.withGeometry;                      // [TEMP] census
        ++g_objectDrawerFrameCounts.pushes;                       // [TEMP] counts
        object->updateGeometry();                                 // PE +0xB4
    }
    else if (object->getGeometryPart() > 0)                       // PE +0xC4
    {
        ++g_objectDrawerCensus.withGeometryPart;                  // [TEMP] census
        ++g_objectDrawerFrameCounts.pushes;                       // [TEMP] counts
        // THE result IS discarded.  0x100F7C1E calls it and drops the matrix; the only
        // effect that can matter is whatever recomputing it does.  Shipped, reproduced.
        object->getAbsoluteTransformation();                      // PE +0x80
        object->updateGeometry();
    }
    else
    {
        ++g_objectDrawerCensus.nothingToDraw;                     // [TEMP] census
    }
}

// sub_100F7E80 - the per-object visual update: hand each object the frame time and its distance
// from the camera.
// The +0x0C flag limits visual updates to alternating frames using the shared toggle.
// PE 0x100F7E80
void objectDrawerVisualDistanceUpdate(unsigned char alternateFrames, dx9rend::IRenderView* view,
                                      ObjectDrawerSet& set, float time)
{
    if (alternateFrames && g_objectDrawerVisualTick != 1)
        return;

    const bool counting = objectDrawerCounting();                 // [TEMP] counts
    const double start = counting ? objectDrawerClockMs() : 0.0;

    for (ObjectDrawerSet::iterator cursor = set.begin(); cursor != set.end(); ++cursor)
    {
        world::IObject* const object = *cursor;

        // *(object + 5) & 0x10 - bit 12 of m_flags, read as a byte.  The enum does not name it.
        if ((object->getFlags() & 0x00001000u) == 0)
            continue;

        // The camera is the view matrix translation row; the object's is its visual transform.
        const Mat4* const viewMatrix = view->getViewMatrixPtr();          // +0x64
        const Mat4& objectMatrix = object->getVisualAbsoluteTransformation();  // PE +0x8C

        const float dx = viewMatrix->m[12] - objectMatrix.m[12];
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
        // [CHOSEN, not recovered] Only x is spilled before the x87 sum z*z + y*y + x*x.
        using namespace bf2x87;
        const Real dy = sub(wide(viewMatrix->m[13]), wide(objectMatrix.m[13]));
        const Real dz = sub(wide(viewMatrix->m[14]), wide(objectMatrix.m[14]));
        const float distance = store(squareRoot(add(add(mul(dz, dz), mul(dy, dy)),
            mul(wide(dx), wide(dx)))));
#else
        const float dy = viewMatrix->m[13] - objectMatrix.m[13];
        const float dz = viewMatrix->m[14] - objectMatrix.m[14];
        const float distance = static_cast<float>(::sqrt(static_cast<double>(dz * dz + dy * dy + dx * dx)));
#endif

        ++g_objectDrawerFrameCounts.visualUpdates;                         // [TEMP] counts
        object->handleVisualUpdate(time, distance);                        // PE +0xA4
    }

    if (counting)                                                          // [TEMP] counts
        g_objectDrawerFrameCounts.visualUpdateMs += objectDrawerClockMs() - start;

    g_objectDrawerVisualTick = alternateFrames ? 0u : 1u;
}

// [CHOSEN, not recovered] Restrict the native bridge to its two attested caller slots:
// PE 0x100F97D6 (collision) and 0x100F9045 (noncollision).
void objectDrawerQueryGrid(bool collision, const void* frustum, ObjectDrawerSet& out,
                           ObjectDrawerFlagPredicator* predicator, float time)
{
#if defined(_WIN32)
    // In the native build, out is the host's std::vector; the plugin ABI uses its own layout.
    typedef void (__thiscall* QueryFn)(void*, const void*, void*,
                                       void*, int, float, float);
    void* const manager = ::dice::hfe::objectManager;
    void** const vtbl = *reinterpret_cast<void***>(manager);
    reinterpret_cast<QueryFn>(vtbl[(collision ? 0x40 : 0x4C) / 4])(
        manager, frustum, &out, predicator, 1, 0.0f, time);
#else
    // [CHOSEN, not recovered] Non-PE builds link the native world::ObjectManager, whose grid-query
    // overloads follow the ELF table order (ObjectManager.h): the PE offsets +0x40/+0x4C name
    // other overloads there (+0x40 is the sphere query), so the frustum queries returned nothing
    // and no static, bundled or skinned mesh was ever submitted.
    // Called by name instead; ObjectDrawerFlagPredicator keeps ObjectPredicator's table.
    world::ObjectManager* const manager =
        reinterpret_cast<world::ObjectManager*>(::dice::hfe::objectManager);
    const Frustum& f = *static_cast<const Frustum*>(frustum);
    world::ObjectPredicator* const pred = reinterpret_cast<world::ObjectPredicator*>(predicator);
    if (collision)
        manager->getObjectsFromGrid(f, out, pred, true, 0.0f, time);
    else
        manager->getNoCollisionObjectsFromGrid(f, out, pred, true, 0.0f, time);
#endif
}

// Handles the drawer's event subobject and updates the outer frame gate.
// [UNRESOLVED] Event data at +0x2C must point to a word compared with 4; neither pointer is guarded.
// PE 0x100F7C70
char objectDrawerAlternateFramesEvent(int id, void* data, unsigned char& alternateFrames)
{
    if (id != 1)
        return static_cast<char>(id - 1);

    // `data` is the notification node; PE +0x2C is its payload pointer, m_data (asserted below).
#if defined(_M_IX86)
    static_assert(offsetof(NotificationEventNode, m_data) == 0x2C, "retail PE notification payload");
#endif
    const unsigned int* const probe = static_cast<const unsigned int*>(
        static_cast<NotificationEventNode*>(static_cast<EventNode*>(data))->m_data);

    const char result = (*probe == 4u) ? 1 : 0;
    alternateFrames = static_cast<unsigned char>(result);
    return result;
}

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
