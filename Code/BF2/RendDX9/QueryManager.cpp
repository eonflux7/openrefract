// Owns D3D query wrappers and recreates supported queries across device reset.

#ifdef BF2_IMAGE_RENDDX9

#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/Frontier.h"
#include "RendDX9Base.h"
#include "QueryManager.h"
#include "../GeomMisc/Debug.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <set>
#include <stddef.h>

namespace dice {
namespace hfe {
namespace geom { int readRendererOcclusionQuery(void* query); }   // Geom/SkyDome.cpp - PE 0x10004050
namespace dx9rend {

#include "QueryManagerShared.inc"   // Query, QueryManager and the seams

// Replaces the D3D query when supported; unsupported occlusion records only its type.
// Requires the published renderer and device.

// PE 0x10003FD0
void Query::create(int type, bool occlusionEnabled)
{
    RD9_TRACE_AT("dice::hfe::dx9rend::Query::create", this, 0x00);

    if (!occlusionEnabled && type == D3DQUERYTYPE_OCCLUSION)
    {
        m_type = type;
        return;
    }
    if (m_d3dQuery)
    {
        m_d3dQuery->Release();
        m_d3dQuery = 0;
    }
    RendDX9Base* const base = static_cast<RendDX9Base*>(g_rendererBase);
    base->device->CreateQuery(static_cast<D3DQUERYTYPE>(type), &m_d3dQuery);
    m_type = type;
}


// QueryManager_ctor, 0x10004550, read in full.

// Occlusion-query failure clears both support flags; event-query failure leaves them unchanged.
// Only supported query types are inserted into the set.

// PE 0x10004550.
QueryManager::QueryManager(IDirect3DDevice9* device)
    : m_vptr(const_cast<void**>(kQueryManagerVtable))
    , m_occlusionEnabled(1)
    , m_occlusionSupported(1)
{
    // The two sets (sub_100047E0 + the self-linking, on +0x04 and +0x10) are constructed as members.

    IDirect3DQuery9* probe = 0;
    if (device->CreateQuery(D3DQUERYTYPE_OCCLUSION, &probe) != D3D_OK)
    {
        ::renddx9abi::Debug(DebugTypeError,
            "C:\\dice\\Projects\\BF2Branches\\Patch_1_50\\Code\\BF2\\RendDX9\\QueryManager.cpp",
            37, "") << "TL: HW does NOT support D3DQUERYTYPE_OCCLUSION. (Tell me, then press ignore!)";
        m_occlusionEnabled = 0;
        m_occlusionSupported = 0;
    }
    else
    {
        m_supportedTypes.insert(D3DQUERYTYPE_OCCLUSION);
        probe->Release();
    }

    if (device->CreateQuery(D3DQUERYTYPE_EVENT, &probe) != D3D_OK)
    {
        ::renddx9abi::Debug(DebugTypeError,
            "C:\\dice\\Projects\\BF2Branches\\Patch_1_50\\Code\\BF2\\RendDX9\\QueryManager.cpp",
            51, "") << "TL: HW does NOT support D3DQUERYTYPE_EVENT. (Tell me, then press ignore!)";
    }
    else
    {
        m_supportedTypes.insert(D3DQUERYTYPE_EVENT);
        probe->Release();
    }

    // the constructor's last act, 0x100046F4..0x100046FD:
    //     mov ecx, dword_1023B970; push 3; push edi (= this); call sub_10009D60
    // i.e. RendDX9_registerDeviceLostResetListener(this, 3) - the object's only vptr IS the
    // listener table (0x101DC4DC). Registered after the two probes, which is why no probe query
    // is ever tracked. The matching detach is the destructor's first call (0x100044E6, see below).
    registerDeviceLostResetListener(static_cast<void*>(this), 3);
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
