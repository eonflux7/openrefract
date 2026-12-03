// rend-rewrite M6.18: the query manager for the Vulkan renderer (RendDX9/QueryManager.cpp in the
// D3D9 build). The bookkeeping is RendDX9/QueryManagerShared.inc, as in the D3D9 build; this file is
// its device side.
//
// There are no D3D9 queries: the manager supports no query type, as retail's does on hardware
// whose probes fail, without the probes' error reports. A query asked for is a wrapper of type -1
// with no D3D query, which every user already handles (the fence pair issues and waits on nothing,
// the occlusion read finds no result), and hardware occlusion stays off. The Vulkan renderer neither
// creates frame-latency fences (Adapter/Renderer.cpp) nor draws the sun flare's occlusion pass.
// Design: docs/subsystems/renderer/progress/m6/18-link.md.

#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/QueryManager.h"

#include <cstdio>
#include <cstdlib>
#include <new>
#include <set>
#include <stddef.h>

namespace dice {
namespace hfe {
namespace geom { int readRendererOcclusionQuery(void* query); }   // Geom/SkyDome.cpp
namespace dx9rend {

#include "../../BF2/RendDX9/QueryManagerShared.inc"   // Query, QueryManager and the seams

// Reached only for a supported type, and this manager supports none; the type is recorded as for an
// occlusion query while hardware occlusion is off.
void Query::create(int type, bool)
{
    m_type = type;
}

// No probes: no type is supported and hardware occlusion is off and cannot be turned on.
QueryManager::QueryManager(IDirect3DDevice9*)
    : m_vptr(const_cast<void**>(kQueryManagerVtable))
    , m_occlusionEnabled(0)
    , m_occlusionSupported(0)
{
    registerDeviceLostResetListener(static_cast<void*>(this), 3);
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice
