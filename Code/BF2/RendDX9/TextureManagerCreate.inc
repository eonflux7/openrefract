// TextureManager::create2DOrVolumeTexture and createCubeTexture, the D3D9 creation of a code-made
// texture. Included by TextureManager.cpp, so it sees the class and the unit's helpers; not a
// translation unit of its own. The Vulkan build includes RendVk/Texture/TextureManagerCreate.inc in
// its place (rend-rewrite M6.16).

// Creates or recreates a 2D/volume wrapper, using stored parameters for recreation.
// OOM permanently switches to managed storage before retry; repeated OOM reaches the
// unchecked attach path. Other creation failures return null.
// PE 0x10018060.
EngineTexture* TextureManager::create2DOrVolumeTexture(unsigned int w, unsigned int h,
                                                       unsigned int depth, unsigned int format,
                                                       unsigned int mips, unsigned int usage,
                                                       EngineTexture* tex)
{
    IDirect3DTexture9*       tex2D  = 0;
    IDirect3DVolumeTexture9* texVol = 0;
    HRESULT hr;

    for (;;)
    {
        tex2D = 0;
        texVol = 0;

        if (tex && tex->recreateFromStored)
        {
            // The device-reset arm: every parameter from the wrapper, usage from the caller.
            if (tex->depth <= 1)
                hr = m_device->CreateTexture(tex->width, tex->height, tex->mipLevels, usage,
                                             static_cast<D3DFORMAT>(tex->format),
                                             static_cast<D3DPOOL>(tex->pool), &tex2D, 0);
            else
                hr = m_device->CreateVolumeTexture(tex->width, tex->height, tex->depth,
                                                   tex->mipLevels, usage,
                                                   static_cast<D3DFORMAT>(tex->format),
                                                   static_cast<D3DPOOL>(tex->pool), &texVol, 0);
        }
        else
        {
            if (static_cast<int>(depth) <= 1)
                hr = m_device->CreateTexture(w, h, mips, usage, static_cast<D3DFORMAT>(format),
                                             static_cast<D3DPOOL>(m_managedTextures), &tex2D, 0);
            else
                hr = m_device->CreateVolumeTexture(w, h, depth, mips, usage,
                                                   static_cast<D3DFORMAT>(format),
                                                   static_cast<D3DPOOL>(m_managedTextures),
                                                   &texVol, 0);
        }

        if (SUCCEEDED(hr))
            break;

        if (hr != D3DERR_OUTOFVIDEOMEMORY && hr != E_OUTOFMEMORY)
        {
            // The non-OOM failure arm. Only R8G8B8 gets a diagnostic; everything else fails silent.
            if (format == 20)
                ::renddx9abi::logf("TextureManager.cpp:460: Texture %s is a 24-bit texture, this "
                                   "format is not supported. Please fix content.",
                                   m_originLabel.c_str());
            return 0;
        }

        if (m_managedTextures == 1)
        {
            // TextureManager.cpp:453 - "Failed to create dx texture even after going managed."
            ::renddx9abi::logf("TextureManager.cpp:453: Failed to create dx texture even after "
                               "going managed: hr=0x%08X", static_cast<unsigned int>(hr));
            break;   // fall through to the attach block with tex2D == texVol == 0, as shipped
        }

        m_managedTextures = 1;
        if (tex)
            tex->pool = 1;
        // and retry
    }

    if (!tex)
    {
        void* storage = ::renddx9abi::engineAlloc(sizeof(EngineTexture));   // retail: 0x7C
        tex = storage ? textureCtor(storage) : 0;
    }

    unsigned int desc[7];
    desc[0] = w; desc[1] = h; desc[2] = depth; desc[3] = mips; desc[4] = format;
    desc[6] = 0x7FFFFFFF;

    IDirect3DBaseTexture9* base = 0;
    if (tex2D)
    {
        desc[5] = 3;                                       // D3DRTYPE_TEXTURE
        tex2D->QueryInterface(kIID_BaseTexture9, reinterpret_cast<void**>(&base));
        textureAttach(tex, base, desc);

        D3DSURFACE_DESC sd;
        tex2D->GetLevelDesc(0, &sd);
        if (sd.Pool == D3DPOOL_MANAGED && tex->priority >= 15)
            base->SetPriority(static_cast<DWORD>(tex->priority));

        tex2D->Release();
        base->Release();
        return tex;
    }

    // the volume arm - and, after a double-OOM give-up, the arm the shipped body reaches with
    // texVol NULL, where this QI dereferences it. See the function comment.
    desc[5] = 4;                                           // D3DRTYPE_VOLUMETEXTURE
    texVol->QueryInterface(kIID_BaseTexture9, reinterpret_cast<void**>(&base));
    textureAttach(tex, base, desc);
    texVol->Release();
    base->Release();
    return tex;
}


// TextureManager_createCubeTexture, read in full. Simpler than the 2D path: no OOM
// retry, no recreate arm, no SetPriority.
//     CreateCubeTexture(EdgeLength, Levels, Usage, Format, m_managedTextures, &cube, 0) - slot 25
//     failure: TextureManager.cpp:535 "Failed to create dx texture." and return 0
//     success: desc = {W, W, 1, Mips, Format, 5, 0x7FFFFFFF}, QI + attach, release both, return
// PE 0x10017C00.
EngineTexture* TextureManager::createCubeTexture(unsigned int w, unsigned int format,
                                                 unsigned int mips, unsigned int usage,
                                                 EngineTexture* tex)
{
    if (!tex)
    {
        void* storage = ::renddx9abi::engineAlloc(sizeof(EngineTexture));   // retail: 0x7C
        tex = storage ? textureCtor(storage) : 0;
    }

    IDirect3DCubeTexture9* cube = 0;
    const HRESULT hr = m_device->CreateCubeTexture(w, mips, usage,
                                                   static_cast<D3DFORMAT>(format),
                                                   static_cast<D3DPOOL>(m_managedTextures),
                                                   &cube, 0);
    if (hr != 0)
    {
        ::renddx9abi::Debug diagnostic(DebugTypeError, kTextureManagerFile, 535, "");
        const char* const description = textureErrorDescription(hr);
        diagnostic << "Failed to create dx texture. " << description;
        return 0;
    }

    unsigned int desc[7];
    desc[0] = w; desc[1] = w; desc[2] = 1; desc[3] = mips; desc[4] = format;
    desc[5] = 5;                                           // D3DRTYPE_CUBETEXTURE
    desc[6] = 0x7FFFFFFF;

    IDirect3DBaseTexture9* base = 0;
    cube->QueryInterface(kIID_BaseTexture9, reinterpret_cast<void**>(&base));
    textureAttach(tex, base, desc);
    cube->Release();
    base->Release();
    return tex;
}
