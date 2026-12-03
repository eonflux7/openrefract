// VideoTarget's D3D9 texture: creation, the frame copy, release and the device-loss listener's
// bodies, moved here unchanged. Included by Video.cpp, not a translation unit of its own. The Vulkan
// build includes RendVk/Movie/VideoTarget.inc in its place (rend-rewrite M6.16).

// sub_1015A6D0, in the shipped order: release the previous surface then texture, ask the device for
// its caps, choose default+D3DUSAGE_DYNAMIC when D3DCAPS2_DYNAMICTEXTURES is advertised and managed
// otherwise (both X8R8G8B8, one level), fail on any nonzero D3DX result, take level 0's surface and
// cache its description. The shipped AddRef/Release pairs around GetSurfaceLevel are a smart-pointer
// artefact with no net effect and are not reproduced.
bool VideoTarget::create(unsigned int w, unsigned int h)
{
    destroyTexture();
    IDirect3DDevice9* dev = static_cast<IDirect3DDevice9*>(::dice::hfe::dx9rend::renderDevice());
    if (!dev)
        return false;       // [CHOSEN] the shipped body dereferences the device unconditionally;
                            // the harness host can be device-less.
    D3DCAPS9 caps;
    ::memset(&caps, 0, sizeof(caps));
    dev->GetDeviceCaps(&caps);
    m_dynamic = (caps.Caps2 & D3DCAPS2_DYNAMICTEXTURES) ? 1 : 0;

    long hr;
    if (m_dynamic)
        hr = D3DXCreateTexture(dev, w, h, 1, D3DUSAGE_DYNAMIC, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT,
                               &m_texture);
    else
        hr = D3DXCreateTexture(dev, w, h, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &m_texture);
    if (hr != 0)
        return false;

    m_texture->GetSurfaceLevel(0, &m_surface);
    m_surface->GetDesc(&m_desc);
    return true;
}

// The middle of sub_1015A950 (Video::doFrame), verbatim: lock level 0's surface with
// D3DLOCK_DISCARD only for the dynamic flavour, BinkCopyToBuffer into it as 32-bit bgra with
// binkcopyall (the whole frame every time - a discarded dynamic surface holds nothing from the
// previous frame), destheight = the surface description's height (not the movie's), then unlock.
// The shipped body does not test the lock result; reproduced as shipped.
#if BF2_VIDEO_BINK
void VideoTarget::copyFrame(::renddx9abi::HBINK hbink)
{
    D3DLOCKED_RECT lr;
    const unsigned long lockFlags = (m_dynamic == 1) ? D3DLOCK_DISCARD : 0;
    m_surface->LockRect(&lr, 0, lockFlags);
    ::renddx9abi::BinkCopyToBuffer(hbink, lr.pBits, lr.Pitch, m_desc.Height, 0, 0,
                                   ::renddx9abi::BINK_COPYALL | ::renddx9abi::BINK_SURFACE_32BGRA);
    m_surface->UnlockRect();
}
#endif

void VideoTarget::destroyTexture()
{
    if (m_surface) { m_surface->Release(); m_surface = 0; }
    if (m_texture) { m_texture->Release(); m_texture = 0; }
}


// Releases the video surface and texture but retains their pointer values as the reset gate.
// Requires a nonnull texture: AddRef and Release occur before the null guards.

void VideoTarget::onDeviceLost()
{
    m_texture->AddRef();
    m_texture->Release();
    if (m_surface)
        m_surface->Release();
    if (m_texture)
        m_texture->Release();
}


// Recreates resources only when the old texture pointer is nonnull, clearing both stored pointers first.
// Creation failure is ignored and leaves the texture unavailable for the next device-loss callback.

void VideoTarget::onDeviceReset()
{
    if (m_texture)
    {
        const unsigned int w = m_desc.Width;               // read before the two stores
        m_surface = 0;
        m_texture = 0;
        create(w, m_desc.Height);
    }
}
