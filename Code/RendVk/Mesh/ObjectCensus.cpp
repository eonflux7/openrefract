// rend-rewrite M3.6: the per-type counts of the ObjectDrawer's walk; see ObjectCensus.h. Built into
// the renderer image, where the drawer and the geometry types live.
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/BundledMesh.h"
#include "../../BF2/Geom/BundledMeshTemplate.h"
#include "../../BF2/Geom/IGeometryTemplate.h"
#include "../../BF2/Geom/ObjectDrawer.h"
#include "../../BF2/Geom/SkinnedMesh.h"
#include "../../BF2/Game/Objects/IObject.h"
#include "../../BF2/Game/Objects/ObjectLayoutAccess.h"

#include "ObjectCensus.h"

#include "../D3D9Off/Bridge.h"

#include <cstring>
#include <unordered_map>
#include <vector>

namespace dice {
namespace hfe {
namespace geom {

namespace {

// The template class ids (BF2Render.cpp, setLods).
constexpr unsigned int kStaticClass = 0x870CA653u;
constexpr unsigned int kSkinnedClass = 0x870CA652u;
constexpr unsigned int kBundledClass = 0x870CA651u;

// The matrices of one geometry as last walked.
struct Seen
{
    uint64_t frame = 0;
    std::vector<Mat4> matrices;
};

struct Counts
{
    uint64_t objects = 0, statics = 0, bundled = 0, skinned = 0, other = 0;
    uint64_t parts = 0, changedParts = 0, bones = 0, changedBones = 0;
};

struct State
{
    uint64_t frame = 0;
    std::unordered_map<const void*, Seen> seen;
};

State& state()
{
    static State s;
    return s;
}

// Compares `count` matrices with the copy and updates it; returns how many differ.
uint64_t compare(Seen& seen, const Mat4* const* pointers, const Mat4* array, uint32_t count)
{
    if (seen.matrices.size() != count)
        seen.matrices.assign(count, Mat4());
    uint64_t changed = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const Mat4* const m = pointers ? pointers[i] : array + i;
        if (!m)
            continue;
        if (std::memcmp(&seen.matrices[i], m, sizeof(Mat4)) != 0)
        {
            seen.matrices[i] = *m;
            ++changed;
        }
    }
    return changed;
}

void countObject(State& s, Counts& c, world::IObject* object)
{
    if (!object)
        return;
    const unsigned int flags = object->getFlags();
    if ((flags & world::IObject::OFIsDisabled) != 0 || (flags & world::IObject::OFIsVisible) == 0)
        return;
    ++c.objects;
    void* geometry = world::object_detail::LayoutAccess::geometry(object);
    while (geometry)
    {
        typedef void* (__thiscall* GetTemplateFn)(void*);
        typedef void* (__thiscall* NextFn)(void*);
        void** const vtbl = *reinterpret_cast<void***>(geometry);
        IGeometryTemplate* const t =
            static_cast<IGeometryTemplate*>(reinterpret_cast<GetTemplateFn>(vtbl[0x38 / 4])(geometry));
        const unsigned int id = t ? t->getClassId() : 0u;
        if (id == kStaticClass)
            ++c.statics;
        else if (id == kBundledClass)
        {
            ++c.bundled;
            const BundledMesh* const b = static_cast<const BundledMesh*>(geometry);
            const uint32_t count = b->getPartCount();
            c.parts += count;
            Seen& seen = s.seen[geometry];
            seen.frame = s.frame;
            if (b->m_partTransforms)
                c.changedParts += compare(seen, b->m_partTransforms, nullptr, count);
        }
        else if (id == kSkinnedClass)
        {
            ++c.skinned;
            const SkinnedMesh* const k = static_cast<const SkinnedMesh*>(geometry);
            const uint32_t count = k->m_boneTransformCount;
            c.bones += count;
            Seen& seen = s.seen[geometry];
            seen.frame = s.frame;
            if (k->m_boneTransforms)
                c.changedBones += compare(seen, nullptr, k->m_boneTransforms, count);
        }
        else
            ++c.other;
        geometry = reinterpret_cast<NextFn>(vtbl[0xCC / 4])(geometry);
    }
}

} // namespace

void objectDrawerCount(void* drawerPointer)
{
    ::rendvk::gfx::Device* const device = ::rendvk::bridge::device();
    if (!device || !device->timing() || !drawerPointer)
        return;
    State& s = state();
    ++s.frame;
    const ObjectDrawer* const drawer = static_cast<const ObjectDrawer*>(drawerPointer);
    Counts c;
    for (world::IObject* object : drawer->m_visibleSet)
        countObject(s, c, object);
    for (world::IObject* object : drawer->m_drawSet)
        countObject(s, c, object);
    // Geometries not walked for a while are forgotten (they may be gone, and their addresses reused).
    if (s.frame % 256 == 0)
        for (auto it = s.seen.begin(); it != s.seen.end();)
            it = s.frame - it->second.frame > 256 ? s.seen.erase(it) : ++it;

    device->addCount("census objects", c.objects);
    device->addCount("census static", c.statics);
    device->addCount("census bundled", c.bundled);
    device->addCount("census skinned", c.skinned);
    device->addCount("census other", c.other);
    device->addCount("census bundled parts", c.parts);
    device->addCount("census bundled changed parts", c.changedParts);
    device->addCount("census skinned bones", c.bones);
    device->addCount("census skinned changed bones", c.changedBones);
}

} // namespace geom
} // namespace hfe
} // namespace dice
