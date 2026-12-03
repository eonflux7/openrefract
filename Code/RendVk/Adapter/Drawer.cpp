// rend-rewrite M3.7: the engine adapter, the Vulkan build's ObjectDrawer. Retail layer (README,
// Rules). Design: docs/subsystems/renderer/ (M3.7).
//
// The renderer creates it in the ObjectDrawer's place: ModuleGeom registers createObjectDrawer
// under `dice.hfe.geom.ObjectDrawer`, and Renderer::initialize creates it. Every caller reaches it
// as it reaches the drawer, through the drawer's 16-slot table (Geom/ObjectDrawer.h has the slots)
// and its one-slot ECCore handler, so the slots keep their offsets.
//
// It keeps the calls the engine relies on, through the engine-facing half the D3D9 drawer also uses
// (Geom/ObjectDrawerEngine.h), in retail's order: the collision grid query and the visual updates on
// its members (updateVisible, +0x14); the per-object call that pushes transforms, the non-collision
// query, its visual updates and its per-object calls (draw, +0x10). It does not sort the sets, build
// occluders or cull against them. At the deferred pass (+0x18) it walks each object's geometry chain
// and calls each mesh's +0x18, which since M5.2 keeps only what the engine sees of retail's draw (the
// frame stamps, the height probes, the lod selection; Mesh/*Draw.inc); any other geometry (the
// compiled roads) is logged once per class and skipped (M5). Then the scene walk (SceneWalk.h) hands
// every geometry of every object in the world to the GPU scene, seen or not.
//
// The occlusion queries have no caller: the overgrowth's (+0x38) since M5.5, the undergrowth's
// (+0x3C) since M5.6; both stop. The editor's entry points
// (+0x1C, +0x20) stop: the editor stays on RendDX9.
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/PluginModules.h"
#include "../../BF2/Core/EventManager.h"
#include "../../BF2/Game/Objects/IObject.h"
#include "../../BF2/Game/Objects/ObjectLayoutAccess.h"
#include "../../BF2/Geom/IGeometryTemplate.h"
#include "../../BF2/Geom/ObjectDrawerEngine.h"
#include "../../BF2/GeomMisc/Debug.h"
#include "../../BF2/RendMisc/IRenderView.h"

#include "Census.h"
#include "SceneWalk.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <set>

namespace dice {
namespace hfe {
namespace geom {

namespace {

// The template class ids (BF2Render.cpp, setLods).
constexpr unsigned int kStaticClass = 0x870CA653u;
constexpr unsigned int kSkinnedClass = 0x870CA652u;
constexpr unsigned int kBundledClass = 0x870CA651u;

// The adapter object. The first two words are the tables, as in the drawer: the primary table at
// +0x00 and the ECCore handler subobject at +0x04, which the event manager is handed.
struct Drawer
{
    void* const*      vptr;
    void* const*      eventVptr;
    int               refCount = 1;
    unsigned char     alternateFrames = 0;   // the drawer's +0x0C, set by the ECCore event
    bool              visibleRan = false;    // updateVisible ran since the last deferred pass
    bool              drawRan = false;       // draw ran since the last deferred pass
    dx9rend::IRenderView* view = nullptr;
    IBase*            occluder = nullptr;    // held for the +0x30/+0x34 pair; nothing sets one
    ObjectDrawerSet   visible;               // the collision objects in the frustum
    ObjectDrawerSet   drawn;                 // the non-collision objects in the frustum

    Drawer(void* const* table, void* const* eventTable);
    ~Drawer();
};

Drawer* self(void* p)
{
    return static_cast<Drawer*>(p);
}

// The ObjectDrawer's assert (ObjectDrawer.cpp:598 and :638, the shipped file and lines), which
// stops the process in this tree.
void orderError(int line)
{
    ::renddx9abi::Debug(DebugTypeError,
        "C:\\dice\\Projects\\BF2Branches\\Patch_1_50\\Code\\BF2\\Geom\\ObjectDrawer.cpp", line, "")
        << "updateVisible() must be drawn before this!";
}

// One geometry of an object's chain at the deferred pass: its +0x18 with the drawer's arguments, or
// a log line once per class and nothing.
void handOver(Drawer* d, void* geometry)
{
    typedef void  (__thiscall* PassFn)(void*, void*, void*, int);
    typedef void* (__thiscall* GetTemplateFn)(void*);
    void** const vtbl = *reinterpret_cast<void***>(geometry);
    IGeometryTemplate* const t =
        static_cast<IGeometryTemplate*>(reinterpret_cast<GetTemplateFn>(vtbl[0x38 / 4])(geometry));
    const unsigned int id = t ? t->getClassId() : 0u;
    if (id == kStaticClass || id == kBundledClass || id == kSkinnedClass)
    {
        reinterpret_cast<PassFn>(vtbl[0x18 / 4])(geometry, d->view, d->occluder, 1);
        return;
    }
    static std::set<unsigned int> logged;
    if (logged.insert(id).second)
    {
        std::fprintf(stderr, "[rend-vk] adapter: geometry class 0x%08X is not a mesh; not drawn (M5) "
                     "(logged once)\n", id);
        std::fflush(stderr);
    }
}

// The deferred pass over one object: the drawer's own test of its flags, then its geometry chain
// (+0xCC answers the next geometry).
void handOverObject(Drawer* d, world::IObject* object)
{
    if (!object)
        return;
    const unsigned int flags = object->getFlags();
    if ((flags & world::IObject::OFIsDisabled) != 0 || (flags & world::IObject::OFIsVisible) == 0)
        return;
    typedef void* (__thiscall* NextFn)(void*);
    for (void* geometry = world::object_detail::LayoutAccess::geometry(object); geometry;
         geometry = reinterpret_cast<NextFn>((*reinterpret_cast<void***>(geometry))[0xCC / 4])(geometry))
        handOver(d, geometry);
}

// the primary table's slots

void RD9_THUNK dr_addRef(void* p RD9_THUNK_EDX)
{
    ++self(p)->refCount;
}

int RD9_THUNK dr_getRef(void* p RD9_THUNK_EDX)
{
    return self(p)->refCount;
}

// Decrements, and on zero destroys the adapter and frees it through the engine allocator.
int release(Drawer* d)
{
    const int remaining = --d->refCount;
    if (remaining == 0)
    {
        d->~Drawer();
        ::renddx9abi::engineFree(d);
    }
    return remaining;
}

void* query(Drawer* d, unsigned int iid)
{
    return iid == 1u || iid == IID_IObjectDrawer ? d : nullptr;
}

int RD9_THUNK dr_release(void* p RD9_THUNK_EDX)
{
    return release(self(p));
}

void* RD9_THUNK dr_queryInterface(void* p RD9_THUNK_EDX, unsigned int iid)
{
    return query(self(p), iid);
}

// +0x10
void RD9_THUNK dr_draw(void* p RD9_THUNK_EDX, float time)
{
    Drawer* const d = self(p);
    if (!d->visibleRan)
    {
        orderError(598);
        return;
    }
    for (world::IObject* object : d->visible)
        objectDrawerDrawObject(object);

    d->drawn.clear();
    ObjectDrawerFlagPredicator predicator(world::IObject::OFIsVisible);
    objectDrawerQueryGrid(false, d->view->getFrustumPtr(), d->drawn, &predicator, time);
    objectDrawerVisualDistanceUpdate(d->alternateFrames, d->view, d->drawn, time);
    for (world::IObject* object : d->drawn)
        objectDrawerDrawObject(object);

    d->drawRan = true;
    objectDrawerCensusReport();                            // [TEMP] census, once
}

// +0x14
void RD9_THUNK dr_updateVisible(void* p RD9_THUNK_EDX, float time)
{
    Drawer* const d = self(p);
    d->visible.clear();
    ObjectDrawerFlagPredicator predicator(world::IObject::OFIsVisible);
    sceneWalkNoteCullConstants();
    objectDrawerQueryGrid(true, d->view->getFrustumPtr(), d->visible, &predicator, time);
    objectDrawerVisualDistanceUpdate(d->alternateFrames, d->view, d->visible, time);
    d->visibleRan = true;
}

// +0x18, the deferred pass. The time is not read, as in the drawer.
void RD9_THUNK dr_deferred(void* p RD9_THUNK_EDX, float)
{
    Drawer* const d = self(p);
    if (!d->visibleRan || !d->drawRan)
    {
        orderError(638);
        return;
    }
    d->visibleRan = false;
    d->drawRan = false;

    for (world::IObject* object : d->visible)
        handOverObject(d, object);
    for (world::IObject* object : d->drawn)
        handOverObject(d, object);
    objectDrawerCount(d->visible, d->drawn);
    sceneWalk(d->visible, d->drawn);
}

// +0x1C and +0x20: the editor's colour-map and lightmap burns (QuadPatchEditable.cpp, through
// Renderer::renderScene and slot_0x34). The editor stays on RendDX9.
void RD9_THUNK dr_renderAll(void* RD9_THUNK_EDX)
{
    std::fprintf(stderr, "[FRONTIER] rendvk adapter dice::hfe::geom::ObjectDrawer::slot_0x1C reached "
                 "(the editor's entry point; the editor uses RendDX9)\n");
    std::fflush(stderr);
    std::abort();
}

void RD9_THUNK dr_renderObject(void* RD9_THUNK_EDX, void*)
{
    std::fprintf(stderr, "[FRONTIER] rendvk adapter dice::hfe::geom::ObjectDrawer::slot_0x20 reached "
                 "(the editor's entry point; the editor uses RendDX9)\n");
    std::fflush(stderr);
    std::abort();
}

// +0x24: zero selects the collision set, as in the drawer.
void* RD9_THUNK dr_getObjectVector(void* p RD9_THUNK_EDX, int which)
{
    return which ? &self(p)->drawn : &self(p)->visible;
}

void RD9_THUNK dr_setRenderView(void* p RD9_THUNK_EDX, void* view)
{
    self(p)->view = static_cast<dx9rend::IRenderView*>(view);
}

void* RD9_THUNK dr_getRenderView(void* p RD9_THUNK_EDX)
{
    return self(p)->view;
}

// +0x30: releases the old one before it takes the new, even when they are the same, as the drawer.
void RD9_THUNK dr_setOccluder(void* p RD9_THUNK_EDX, IBase* occluder)
{
    Drawer* const d = self(p);
    if (d->occluder)
    {
        d->occluder->release();
        d->occluder = nullptr;
    }
    d->occluder = occluder;
    if (occluder)
        occluder->addRef();
}

IBase* RD9_THUNK dr_getOccluder(void* p RD9_THUNK_EDX)
{
    return self(p)->occluder;
}

// +0x38 (a geometry): only retail's overgrowth cells asked, and the Vulkan build has none since
// M5.5 (Adapter/Overgrowth.cpp), so reaching it is a bug.
bool RD9_THUNK dr_isGeometryOccluded(void* RD9_THUNK_EDX, void*)
{
    std::fprintf(stderr, "[FRONTIER] ObjectDrawer adapter +0x38 (geometry occlusion) has no caller since M5.5; "
                         "stopping\n");
    std::fflush(stderr);
    std::abort();
}

// +0x3C (a box): only retail's undergrowth render asked, and the Vulkan build has none since M5.6
// (Adapter/Undergrowth.cpp), so reaching it is a bug.
bool RD9_THUNK dr_isBoundsOccluded(void* RD9_THUNK_EDX, void*)
{
    std::fprintf(stderr, "[FRONTIER] ObjectDrawer adapter +0x3C (bounds occlusion) has no caller since M5.6; "
                         "stopping\n");
    std::fflush(stderr);
    std::abort();
}

// The ECCore handler subobject at +0x04.
char RD9_THUNK dr_event(void* p RD9_THUNK_EDX, int category, int id, void* data, void* arg4)
{
    (void)category;
    (void)arg4;
    Drawer* const d = reinterpret_cast<Drawer*>(static_cast<unsigned char*>(p) - offsetof(Drawer, eventVptr));
    return objectDrawerAlternateFramesEvent(id, data, d->alternateFrames);
}

void* const kPrimaryTable[16] =
{
    reinterpret_cast<void*>(&dr_addRef),             // +0x00
    reinterpret_cast<void*>(&dr_getRef),             // +0x04
    reinterpret_cast<void*>(&dr_release),            // +0x08
    reinterpret_cast<void*>(&dr_queryInterface),     // +0x0C
    reinterpret_cast<void*>(&dr_draw),               // +0x10
    reinterpret_cast<void*>(&dr_updateVisible),      // +0x14
    reinterpret_cast<void*>(&dr_deferred),           // +0x18
    reinterpret_cast<void*>(&dr_renderAll),          // +0x1C
    reinterpret_cast<void*>(&dr_renderObject),       // +0x20
    reinterpret_cast<void*>(&dr_getObjectVector),    // +0x24
    reinterpret_cast<void*>(&dr_setRenderView),      // +0x28
    reinterpret_cast<void*>(&dr_getRenderView),      // +0x2C
    reinterpret_cast<void*>(&dr_setOccluder),        // +0x30
    reinterpret_cast<void*>(&dr_getOccluder),        // +0x34
    reinterpret_cast<void*>(&dr_isGeometryOccluded), // +0x38
    reinterpret_cast<void*>(&dr_isBoundsOccluded)    // +0x3C
};

void* const kEventTable[1] =
{
    reinterpret_cast<void*>(&dr_event)
};

Drawer::Drawer(void* const* table, void* const* eventTable)
    : vptr(table), eventVptr(eventTable)
{
    ::dice::hfe::eventManager->registerEventHandler(
        static_cast<EventCategory>(0), reinterpret_cast<IEventListener*>(&eventVptr), 0);
}

Drawer::~Drawer()
{
    ::dice::hfe::eventManager->unregisterEventHandler(
        static_cast<EventCategory>(0), reinterpret_cast<IEventListener*>(&eventVptr));
    if (occluder)
        occluder->release();
}

} // namespace

// The factory ModuleGeom registers under dice.hfe.geom.ObjectDrawer, in the drawer's shape.
IBase* __fastcall createObjectDrawer(unsigned int iid, IBase* outer)
{
    if (outer)
        return nullptr;
    void* const storage = ::renddx9abi::engineAlloc(sizeof(Drawer));
    if (!storage)
        return nullptr;
    Drawer* const d = new (storage) Drawer(kPrimaryTable, kEventTable);
    void* const itf = query(d, iid);
    if (!itf)
        release(d);
    std::fprintf(stderr, "[rend-vk] adapter: the engine adapter replaces the ObjectDrawer\n");
    std::fflush(stderr);
    return static_cast<IBase*>(itf);
}

} // namespace geom
} // namespace hfe
} // namespace dice
