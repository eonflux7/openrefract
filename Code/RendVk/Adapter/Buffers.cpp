// rend-rewrite M6.17: the buffer manager of the Vulkan build. Retail layer (README, Rules;
// decision 12).
//
// The Vulkan flavour replaces RendDX9/BufferManager.cpp with this unit. Nothing draws through a
// retail vertex or index buffer any more, so the buffers the engine still makes (the mesh
// templates' streams, the light manager's, the 2D and debug drawers' rings) are CPU memory of the
// size asked for, locked in place:
//
// - The wrappers keep retail's reference counting: the manager's set holds one reference until
//   bufferManagerCollectUnused or a remove releases it, through the same three-slot table the
//   collector reads.
// - A lock answers the memory at the offset; a whole-buffer lock (a count of zero, or a dynamic
//   discard) answers the start. Nothing is uploaded on unlock.
// - The buffers have no D3D9 object (vertexBufferD3D and indexBufferD3D answer null, which every
//   caller tests); binding one to a stream logs once and binds nothing.
// - A vertex declaration is its element list, behind a small IDirect3DVertexDeclaration9 of our own
//   that answers GetDeclaration, which the mesh imports read; binding one logs once.
// - The pool word is kept for the callers that swap it; device loss and reset have nothing to do.
// - The resource tracker is retail's (RendDX9/ResourceTrackerShared.inc); the buffers register
//   their bytes in it, keyed by their memory.
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/ResourceTracker.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <new>
#include <set>
#include <string>
#include <vector>

namespace dice {
namespace hfe {
namespace dx9rend {

int bitsPerPixel(unsigned int d3dFormat);   // RendDX9Types.cpp
void registerDeviceLostResetListener(DeviceLostResetListener* listener, int priority);   // RendDX9InitShared.inc
extern void* g_bufferManager;

#include "../../BF2/RendDX9/ResourceTrackerShared.inc"

namespace {

void logOnce(const char* what)
{
    static std::set<std::string> logged;
    if (logged.insert(what).second)
        std::fprintf(stderr, "[rend-vk] buffers: %s (logged once)\n", what);
}

// One vertex or index buffer. The first two members are what the collector and retail's inline
// releases read: the three-slot reference table and the count.
struct CpuBuffer
{
    void*                      vptr;
    int                        refCount;
    bool                       index;
    unsigned int               lockCount;
    unsigned int               stride;   // bytes per vertex, or per index
    unsigned int               usage;
    std::vector<unsigned char> bytes;
};

int  RD9_THUNK cb_getRef(void* self RD9_THUNK_EDX) { return static_cast<CpuBuffer*>(self)->refCount; }
void RD9_THUNK cb_nullsub(void* RD9_THUNK_EDX, unsigned int) {}
int  RD9_THUNK cb_addRef(void* self RD9_THUNK_EDX) { return ++static_cast<CpuBuffer*>(self)->refCount; }

void* const kBufferVtable[3] =
{
    reinterpret_cast<void*>(&cb_getRef),    // +0x00
    reinterpret_cast<void*>(&cb_nullsub),   // +0x04
    reinterpret_cast<void*>(&cb_addRef)     // +0x08
};

CpuBuffer* makeBuffer(bool index, unsigned int bytes, unsigned int stride, unsigned int usage)
{
    void* const storage = ::renddx9abi::engineAlloc(sizeof(CpuBuffer));
    if (!storage)
        return 0;
    CpuBuffer* const b = new (storage) CpuBuffer();
    b->vptr = const_cast<void**>(kBufferVtable);
    b->refCount = 1;
    b->index = index;
    b->lockCount = 0;
    b->stride = stride;
    b->usage = usage;
    b->bytes.assign(bytes, 0);
    const int pool = 1;
    resourceTrackerRegister(index ? 2u : 1u, b, bytes, std::string(), &pool, 0);
    return b;
}

void releaseBuffer(void* wrapper)
{
    CpuBuffer* const b = static_cast<CpuBuffer*>(wrapper);
    if (--b->refCount)
        return;
    resourceTrackerRemove(b->index ? 2u : 1u, b);
    b->~CpuBuffer();
    ::renddx9abi::engineFree(b);
}

void* lockBuffer(void* wrapper, unsigned int offset, unsigned int count)
{
    CpuBuffer* const b = static_cast<CpuBuffer*>(wrapper);
    const unsigned int at = offset * b->stride;
    if (at > b->bytes.size() || at + count * b->stride > b->bytes.size())
    {
        std::fprintf(stderr, "[rend-vk] buffers: a lock of %u x %u bytes at %u is outside the %zu-byte "
                             "buffer; refused\n", count, b->stride, at, b->bytes.size());
        return 0;
    }
    ++b->lockCount;
    return b->bytes.data() + at;
}

// A vertex declaration's element list, answered as retail's D3D object would answer it.
class CpuDeclaration : public IDirect3DVertexDeclaration9
{
public:
    explicit CpuDeclaration(const std::vector<D3DVERTEXELEMENT9>& e) : elements(e) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override
    {
        if (out)
            *out = 0;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG left = --refs;
        if (!left)
            delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** out) override
    {
        if (out)
            *out = 0;
        return D3DERR_INVALIDCALL;
    }
    // The elements with the end marker, as D3D9 answers: the count in `count`, the elements copied
    // when `out` is given.
    HRESULT STDMETHODCALLTYPE GetDeclaration(D3DVERTEXELEMENT9* out, UINT* count) override
    {
        if (!count)
            return D3DERR_INVALIDCALL;
        *count = static_cast<UINT>(elements.size());
        if (out)
            std::memcpy(out, elements.data(), elements.size() * sizeof(D3DVERTEXELEMENT9));
        return D3D_OK;
    }

    std::vector<D3DVERTEXELEMENT9> elements;   // the end marker included
    ULONG refs = 1;
};

struct Declaration
{
    void*           vptr;
    int             refCount;
    CpuDeclaration* decl;
};

void* const kDeclarationVtable[3] =
{
    reinterpret_cast<void*>(&cb_getRef),
    reinterpret_cast<void*>(&cb_nullsub),
    reinterpret_cast<void*>(&cb_addRef)
};

// The manager: the pool word, the buffers it holds a reference to and the declaration cache.
class BufferManager : public DeviceLostResetListener
{
public:
    void onDeviceLost() override {}
    void onDeviceReset() override {}
    void onDeviceDestroy() override {}

    int                                    pool = 1;   // D3DPOOL_MANAGED
    std::set<void*>                        vertexBuffers;
    std::set<void*>                        indexBuffers;
    std::map<std::string, Declaration*>    declarations;   // by the elements' bytes
};

BufferManager* manager() { return static_cast<BufferManager*>(g_bufferManager); }

} // anonymous namespace

void* g_bufferManager = 0;

bool createBufferManager(IDirect3DDevice9*)
{
    BufferManager* const bm = new BufferManager();
    g_bufferManager = static_cast<DeviceLostResetListener*>(bm);
    registerDeviceLostResetListener(static_cast<DeviceLostResetListener*>(bm), 3);
    return true;
}

bool bufferManagerShutdown() { return true; }

void destroyBufferManager()
{
    delete manager();
    g_bufferManager = 0;
}

int bufferManagerSwapPool(int value)
{
    if (!manager())
        return 0;
    const int old = manager()->pool;
    manager()->pool = value;
    return old;
}

void* createVertexBuffer(void* bufferManager, unsigned int count, unsigned int stride,
                         const std::string&, unsigned int usage)
{
    BufferManager* const bm = static_cast<BufferManager*>(bufferManager);
    if (!bm)
        return 0;
    CpuBuffer* const b = makeBuffer(false, count * stride, stride, usage);
    if (!b)
        return 0;
    bm->vertexBuffers.insert(b);
    ++b->refCount;   // the manager's reference
    return b;
}

void* bufferManagerCreateVertexBuffer(unsigned int count, unsigned int stride, unsigned int usage,
                                      const char* name)
{
    return createVertexBuffer(g_bufferManager, count, stride, std::string(name), usage);
}

void* bufferManagerCreateIndexBuffer(unsigned int count, unsigned int usage, unsigned int format)
{
    const unsigned int size = static_cast<unsigned int>(bitsPerPixel(format)) / 8u;
    CpuBuffer* const b = makeBuffer(true, count * size, size, usage);
    if (!b)
        return 0;
    manager()->indexBuffers.insert(b);
    ++b->refCount;
    return b;
}

void* vertexBufferLock(void* wrapper, unsigned int offsetVerts, unsigned int countVerts, unsigned int)
{
    return lockBuffer(wrapper, offsetVerts, countVerts);
}

bool vertexBufferUnlock(void* wrapper)
{
    CpuBuffer* const b = static_cast<CpuBuffer*>(wrapper);
    if (!b->lockCount)
        return false;
    --b->lockCount;
    return true;
}

void* indexBufferLock(void* wrapper, unsigned int offsetIndices, unsigned int countIndices, unsigned int)
{
    return lockBuffer(wrapper, offsetIndices, countIndices);
}

bool indexBufferUnlock(void* wrapper)
{
    --static_cast<CpuBuffer*>(wrapper)->lockCount;
    return true;
}

void vertexBufferBindStream(void*, unsigned int)
{
    logOnce("a retail draw bound a vertex buffer; nothing is bound");
}

void indexBufferBind(void*)
{
    logOnce("a retail draw bound an index buffer; nothing is bound");
}

unsigned int vertexBufferStride(void* wrapper) { return static_cast<CpuBuffer*>(wrapper)->stride; }

unsigned int vertexBufferVertexCount(void* wrapper)
{
    const CpuBuffer* const b = static_cast<const CpuBuffer*>(wrapper);
    return static_cast<unsigned int>(b->bytes.size()) / b->stride;
}

unsigned int vertexBufferByteSize(void* wrapper)
{
    return static_cast<unsigned int>(static_cast<CpuBuffer*>(wrapper)->bytes.size());
}

IDirect3DVertexBuffer9* vertexBufferD3D(void*) { return 0; }
IDirect3DIndexBuffer9* indexBufferD3D(void*) { return 0; }

void vertexBufferSetD3D(void*, IDirect3DVertexBuffer9* buffer)
{
    if (buffer)
        logOnce("a D3D9 vertex buffer handed to a wrapper is not kept");
}

void indexBufferSetD3D(void*, IDirect3DIndexBuffer9* buffer)
{
    if (buffer)
        logOnce("a D3D9 index buffer handed to a wrapper is not kept");
}

void vertexBufferAddRef(void* wrapper) { ++static_cast<CpuBuffer*>(wrapper)->refCount; }
void vertexBufferRelease(void* wrapper) { releaseBuffer(wrapper); }
void indexBufferRelease(void* wrapper) { releaseBuffer(wrapper); }

int vertexBufferReleaseReference(void* wrapper)
{
    const int remaining = static_cast<CpuBuffer*>(wrapper)->refCount - 1;
    releaseBuffer(wrapper);
    return remaining;
}

// Releases every buffer only the manager still holds, as retail's collector does.
void bufferManagerCollectUnused()
{
    BufferManager* const bm = manager();
    std::set<void*>* const sets[2] = { &bm->vertexBuffers, &bm->indexBuffers };
    for (std::set<void*>* const set : sets)
    {
        for (std::set<void*>::iterator node = set->begin(); node != set->end();)
        {
            if (static_cast<CpuBuffer*>(*node)->refCount == 1)
            {
                releaseBuffer(*node);
                node = set->erase(node);
            }
            else
                ++node;
        }
    }
}

void bufferManagerRemoveVertexBuffer(void* wrapper)
{
    if (manager()->vertexBuffers.erase(wrapper))
        releaseBuffer(wrapper);
}

void bufferManagerRemoveIndexBuffer(void* wrapper)
{
    if (manager()->indexBuffers.erase(wrapper))
        releaseBuffer(wrapper);
}

void* vertexDeclarationCreate(const void* elements)
{
    const D3DVERTEXELEMENT9* const e = static_cast<const D3DVERTEXELEMENT9*>(elements);
    unsigned int count = 0;
    while (e[count].Stream != 0xFFu)
        ++count;
    const std::string key(reinterpret_cast<const char*>(e), count * sizeof(D3DVERTEXELEMENT9));
    std::map<std::string, Declaration*>& cache = manager()->declarations;
    const std::map<std::string, Declaration*>::iterator hit = cache.find(key);
    if (hit != cache.end())
    {
        ++hit->second->refCount;
        return hit->second;
    }
    Declaration* const d = static_cast<Declaration*>(::renddx9abi::engineAlloc(sizeof(Declaration)));
    d->vptr = const_cast<void**>(kDeclarationVtable);
    d->refCount = 2;   // the caller's and the cache's
    d->decl = new CpuDeclaration(std::vector<D3DVERTEXELEMENT9>(e, e + count + 1));
    cache[key] = d;
    return d;
}

// rend-rewrite M6.18: the Ra declaration cache's create (Ra/RaVertexStreams.cpp), which the D3D9
// build makes on the device: an element list up to and with its end marker, with one reference.
IDirect3DVertexDeclaration9* cpuVertexDeclaration(const D3DVERTEXELEMENT9* elements)
{
    unsigned int count = 0;
    while (elements[count].Stream != 0xFFu)
        ++count;
    return new CpuDeclaration(std::vector<D3DVERTEXELEMENT9>(elements, elements + count + 1));
}

void vertexDeclarationBind(void*)
{
    logOnce("a retail draw bound a vertex declaration; nothing is bound");
}

IDirect3DVertexDeclaration9* vertexDeclarationD3D(void* wrapper)
{
    return static_cast<Declaration*>(wrapper)->decl;
}

void vertexDeclarationRelease(void* wrapper)
{
    Declaration* const d = static_cast<Declaration*>(wrapper);
    if (--d->refCount)
        return;
    d->decl->Release();
    ::renddx9abi::engineFree(d);
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice
