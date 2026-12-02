// rend-rewrite: the D3D9-off stand-in.
//
// In the Vulkan build no D3D9 device exists. The renderer's D3D9 code still runs, and reaches the
// device through the generated forwarding layer (Platform/Gfx/D3D9Forward). The forwarding
// layer's loader (D3D9Off.cpp) hands it this stand-in instead of DXVK. The stand-in keeps
// resources in CPU memory, so loading code works: every draw, clear and state change is counted
// and skipped. The first call of each skipped or refused method is logged to stderr, and a
// summary of all counts is printed at exit; resource creations are counted too. The renderer owns
// the Vulkan device and swapchain (Screen/Screen.h, M6.14): CreateDevice builds the D3D9 device on
// it once the screen is open, and BeginScene, EndScene and Present are refused, since the renderer
// begins and presents the frame itself. Clear still clears the bound back buffer and depth surface
// in a pass on them; depth surfaces have GPU textures, the automatic one being the screen's depth
// target, and locking the back buffer reads the swapchain image back. Draw halves in the renderer
// image reach the frame through Bridge.h.
//
// Compiled against DXVK's native D3D9 headers, like the forwarding layer. Never include this
// from renderer code. Design: docs/rend-rewrite/progress/m0-foundations.md (M0.3).
#ifndef RENDVK_D3D9OFF_D3D9OFF_H
#define RENDVK_D3D9OFF_D3D9OFF_H

#include <d3d9.h>

#include <atomic>
#include <cstring>
#include <initializer_list>

namespace rendvk {
namespace d3d9off {

enum class Kind
{
    skip,    // a draw or state call with nothing to do: D3D_OK
    refuse,  // not implemented by the stand-in: D3DERR_INVALIDCALL, out-pointers nulled
    note,    // implemented, but worth one line in the log (first use only)
    create,  // a resource or object creation: counted for the summary, not logged
};

// One per method. Counts every call; logs the first. All counters are listed at exit.
class Counter
{
public:
    Counter(const char* name, Kind kind);
    void hit();

private:
    const char* name_;
    Kind kind_;
    std::atomic<unsigned long> count_;
    Counter* next_;
    friend void printSummary();
};

// Writes every counter that was hit, highest count first. Registered with atexit.
void printSummary();

inline bool matchIid(REFIID iid, std::initializer_list<const GUID*> iids)
{
    for (const GUID* g : iids)
        if (std::memcmp(&iid, g, sizeof(GUID)) == 0)
            return true;
    return false;
}

// IUnknown for every stand-in object. A sub-object (a texture's surface level, a swap chain's back
// buffer) shares its container's reference count, as D3D9 specifies: its AddRef and Release go to
// the container, and the container owns it.
template <class Derived, class Interface>
class Object : public Interface
{
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override
    {
        if (!out)
            return E_POINTER;
        if (Derived::hasIid(iid))
        {
            *out = static_cast<Interface*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        if (container_)
            return container_->AddRef();
        return ++refs_;
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        if (container_)
            return container_->Release();
        const ULONG left = --refs_;
        if (left == 0)
            delete static_cast<Derived*>(this);
        return left;
    }

    // Makes this object a sub-object of `container`, which must outlive it.
    void setContainer(IUnknown* container) { container_ = container; }

protected:
    // Not virtual: a virtual destructor would add slots to the COM vtable. Release deletes
    // through Derived, so Derived's destructor runs.
    Object() : refs_(1), container_(nullptr) {}
    ~Object() {}

private:
    std::atomic<ULONG> refs_;
    IUnknown* container_;
};

} // namespace d3d9off
} // namespace rendvk

#endif // RENDVK_D3D9OFF_D3D9OFF_H
