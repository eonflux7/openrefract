// The D3D9 creation of SwiffRender's textures: the statements of the shipped bodies moved here
// unchanged (registryGetOrLoad's file arm, PE 0x101B9C30; the upload slots, PE 0x101528E0 and
// 0x101529E0), save that uploadRgba's surface fetch now follows its colour swap, which it does not
// depend on. Included by SwiffRender.cpp, not a translation unit of its own. The
// Vulkan build includes RendVk/Swiff/SwiffRenderTextures.inc in its place (rend-rewrite M6.16).

// A Swiff texture: what a registry record holds, as an IUnknown (recordInit AddRefs it).
typedef IDirect3DTexture9* SwiffImage;

// The file arm: the file's description, then the texture D3DX makes of it. `path` names the file
// for the Vulkan build's log.
inline HRESULT swiffImageFromFile(void* device, const void* bytes, unsigned int size,
                                  const std::string& /*path*/, D3DXIMAGE_INFO& info, SwiffImage& texture)
{
    D3DXGetImageInfoFromFileInMemory(bytes, size, &info);
    return D3DXCreateTextureFromFileInMemory(static_cast<IDirect3DDevice9*>(device),
                                             bytes, size, &texture);
}

// The file arm's read of the first level's description, which nothing uses.
inline void swiffImageDescribe(SwiffImage texture)
{
    IDirect3DSurface9* surface = 0;
    texture->GetSurfaceLevel(0, &surface);
    D3DSURFACE_DESC desc;
    surface->GetDesc(&desc);
    surface->Release();
}

// The upload slots' one-level managed texture; null when D3DX refuses it.
inline SwiffImage swiffImageCreate(unsigned int w, unsigned int h, D3DFORMAT format)
{
    void* device = ::dice::hfe::dx9rend::renderDevice();
    IDirect3DTexture9* tex = 0;
    if (D3DXCreateTexture(static_cast<IDirect3DDevice9*>(device), w, h, 1, 0, format,
                          D3DPOOL_MANAGED, &tex) != 0)
        return 0;
    return tex;
}

// Loads `data` (rows `pitch` bytes apart, of `format`) into the first level. On a refusal the
// texture is released and false returned.
inline bool swiffImageLoad(SwiffImage t, D3DFORMAT format, const void* data, unsigned int pitch,
                           const RECT& rect)
{
    IDirect3DSurface9* surface = 0;
    t->GetSurfaceLevel(0, &surface);
    if (D3DXLoadSurfaceFromMemory(surface, 0, 0, data, format, pitch, 0, &rect, 0xFFFFFFFF, 0) != 0)
    {
        // Shipped defect: the acquired surface reference leaks on refusal.
        if (t) t->Release();
        return false;
    }
    if (surface)
        surface->Release();
    t->GetLevelCount();                         // descriptor's discarded mip-count query
    return true;
}
