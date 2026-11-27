// TextureManager::loadTextureFromFile. Included by TextureManager.cpp in place, where the
// D3D9 renderer defines it; the Vulkan renderer includes RendVk/Texture/TextureManagerLoad.inc
// instead (rend-rewrite M2.5). Not a translation unit of its own.

// Loads a named texture, optionally replacing tex and using the missing-texture fallback.
// Searches global then level-local paths; without fallback, a missing path returns null.
// The selected file must remain available while loading. tex can supply its pool/mip policy.

EngineTexture* TextureManager::loadTextureFromFile(const std::string& name, EngineTexture* tex,
                                                   bool skipChangeWatch, bool useFallback)
{
    std::string path;
    findTexturePath(path, name);

    std::string prefixedName(name);

    if (path.empty())
    {
        std::string level, levelDir;
        readStringSetting("GSLoadLevel", level);
        readStringSetting("GSLevelDirectory", levelDir);

        std::string prefix(levelDir);
        prefix += level;
        prefix += "\\";

        std::string prefixed(prefix);
        prefixed += prefixedName;
        prefixedName = prefixed;

        findTexturePath(path, prefixedName);

        if (path.empty())
        {
            if (!useFallback)
                return 0;

            // TextureManager.cpp:761, severity 6.
            ::renddx9abi::logf("TextureManager.cpp:761: Texture not found: %s", name.c_str());
            path = "common/textures/wantu.dds";
        }
    }

    if (!skipChangeWatch)
    {
        // PE 0x100187CD: the resolved name returned by registration is discarded.
        static_cast<io::IFileChangeManager*>(static_cast<void*>(::dice::hfe::fileChangeManager))
            ->addListener(reinterpret_cast<io::IFileChangeListener*>(this), path, 8);
    }

    m_loadingFileName = prefixedName;

    ::renddx9abi::EngineStream stream;
    stream.open(path, 2, 0, 0);   // shipped: no null check on the returned stream

    D3DXIMAGE_INFO info;
    ::memset(&info, 0, sizeof(info));
    {
        void* probe = ::renddx9abi::engineAlloc(0x7C);
        stream.read(probe, 0x7C);
#if defined(__APPLE__) || defined(BF2_LINUX_CLIENT)
        // [CHOSEN, not recovered] Native codecs need the actual JPEG bytes, whose
        // variable-length headers do not fit the retail DDS streaming probe.
        const auto* signature = static_cast<const unsigned char*>(probe);
        if (signature[0] == 0xff && signature[1] == 0xd8 && stream.getSize() >= 0x7C)
        {
            std::vector<unsigned char> jpeg(static_cast<unsigned int>(stream.getSize()));
            ::memcpy(jpeg.data(), probe, 0x7C);
            stream.read(jpeg.data() + 0x7C, static_cast<unsigned int>(jpeg.size() - 0x7C));
            D3DXGetImageInfoFromFileInMemory(jpeg.data(), static_cast<unsigned int>(jpeg.size()), &info);
            stream.seek(0, 0x7C);
        }
        else
#endif
        D3DXGetImageInfoFromFileInMemory(probe, static_cast<unsigned int>(stream.getSize()), &info);
        ::renddx9abi::engineFree(probe);
    }

    const D3DXIMAGE_INFO originalInfo = info;              // the rep-movsd copy at 0x1001885B keeps
                                                           // the original for the +0x0C stamp

    int mipSkip = 0;
    {
        int cls;
        if (tex && (cls = tex->mipClassIndex, m_mipClasses[cls].enabled))
            mipSkip = m_mipClasses[cls].value;
        else if (cls = m_defaultMipClass, m_mipClasses[cls].enabled)
            mipSkip = m_mipClasses[cls].value;
    }
    seekPastHeaderAndSkippedMips(stream, info, mipSkip);   // return value ignored, as shipped

    int savedManaged = 0;
    if (tex)
    {
        savedManaged = m_managedTextures;
        m_managedTextures = tex->pool;
    }

    EngineTexture* result = 0;

    if (info.ResourceType == D3DRTYPE_TEXTURE)
    {
        const unsigned int fmt = info.Format;
        result = create2DOrVolumeTexture(info.Width, info.Height, 1, fmt, info.MipLevels, 0, tex);
        const int bpp = bitsPerPixel(fmt);
        for (unsigned int mip = 0; mip < info.MipLevels; ++mip)
        {
            int w = static_cast<int>(info.Width >> mip);  if (w < 1) w = 1;
            int h = static_cast<int>(info.Height >> mip); if (h < 1) h = 1;
            if (w >= m_smallestMipSide && h >= m_smallestMipSide)
            {
                TextureLockRecord* rec = textureLock(result, mip, 0x7FFFFFFF);
                stream.read(rec->pBits, static_cast<unsigned int>(bpp * w * h / 8));
                textureUnlock(result, rec);
            }
        }
    }
    else if (info.ResourceType == D3DRTYPE_VOLUMETEXTURE)
    {
        const unsigned int fmt = info.Format;
        result = create2DOrVolumeTexture(info.Width, info.Height, info.Depth, fmt,
                                         info.MipLevels, 0, tex);
        const int bpp = bitsPerPixel(fmt);
        for (unsigned int mip = 0; mip < info.MipLevels; ++mip)
        {
            int w = static_cast<int>(info.Width >> mip);  if (w < 1) w = 1;
            int h = static_cast<int>(info.Height >> mip); if (h < 1) h = 1;
            int d = static_cast<int>(info.Depth >> mip);  if (d < 1) d = 1;
            TextureLockRecord* rec = textureLock(result, mip, 0x7FFFFFFF);
            stream.read(rec->pBits, static_cast<unsigned int>(bpp * w * h * d / 8));
            textureUnlock(result, rec);
        }
    }
    else
    {
        const unsigned int originalMips = info.MipLevels;
        if (deviceCapsPixelShaderMajor() < 2)              // sub_100010D0 on dword_1023B980
            info.MipLevels = 1;
        const unsigned int fmt = info.Format;
        result = createCubeTexture(info.Width, fmt, info.MipLevels, 0, tex);
        const int bpp = bitsPerPixel(fmt);
        for (int face = 0; face < 6; ++face)
        {
            for (unsigned int mip = 0; mip < originalMips; ++mip)
            {
                unsigned int edge = info.Width >> mip;
                if (static_cast<int>(edge) < 4)
                    edge = 4;
                const int bytes = static_cast<int>(bpp * edge * edge) / 8;
                if (mip < info.MipLevels)
                {
                    TextureLockRecord* rec = textureLock(result, mip, static_cast<unsigned int>(face));
                    stream.read(rec->pBits, static_cast<unsigned int>(bytes));
                    textureUnlock(result, rec);
                }
                else
                {
                    stream.seek(1, bytes);                 // vslot +0x30 mode 1 - relative
                }
            }
        }
    }

    if (tex)
        m_managedTextures = savedManaged;

    stream.close();                                        // vslot +0x08

    textureSetFileInfo(result, &originalInfo);             // sub_10014820 - the PRE-skip info
    m_loadingFileName = "";                                // string::clear

    ::renddx9abi::logf("TextureManager: loaded \"%s\" -> 0x%08X  %ux%ux%u fmt=%u type=%u mips=%u "
                       "(file had %u) pool=%d skip=%d",
                       path.c_str(), ::renddx9abi::addr(result),
                       info.Width, info.Height, info.Depth, info.Format, info.ResourceType,
                       info.MipLevels, originalInfo.MipLevels,
                       result ? result->pool : -1, mipSkip);
    return result;
}
