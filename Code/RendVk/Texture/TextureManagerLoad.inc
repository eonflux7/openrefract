// rend-rewrite M2.5: TextureManager::loadTextureFromFile in the Vulkan build. Included by
// Code/BF2/RendDX9/TextureManager.cpp in place of RendDX9/TextureManagerLoad.inc, so it sees the
// class and the unit's helpers. Not a translation unit of its own.
//
// The file is found, watched and replaced by wantu.dds exactly as the D3D9 load does, and the same
// mip classes and smallest mip side pick the levels it keeps (seekPastHeaderAndSkippedMips). The
// image then goes straight into a gfx::Texture (Texture/Texture.h): our own DDS reader in place of
// D3DX, no D3D9 texture and no CPU copy. Each kept level is read as the D3D9 load reads it - the
// same byte counts, the 2D levels under the smallest mip side not read, the cube levels clamped to
// four texels - and uploaded; a level the D3D9 load leaves unread is uploaded as zeros, as DXVK
// creates a managed texture. A file that is not a DDS file, or whose format has no GPU format, is
// logged and left without an image (the bridge would have needed a D3D9 texture for it).
//
// The 16-bit colour formats (R5G6B5, A1R5G5B5, X1R5G5B5, A4R4G4B4, X4R4G4B4) are stored expanded
// to bgra8 (texture::loadFormat, expand16; M3.5), since they have no sRGB form and the material
// system reads colour textures through sRGB views. The texture keeps the file's D3D9 format, and a
// lock packs the level back into it (Texture.cpp).
//
// A load into the system-memory pool (D3DPOOL_SYSTEMMEM, 2) makes a CPU texture in D3D9: the GPU
// never samples it, and it is only copied from (UpdateSurface; the name tags' icons, the font's
// "_sys" pages). Its kept levels go into the texture's CPU image in the file's D3D9 format
// (EngineTexture::cpuImage, M6.16), read exactly as for a GPU texture.
//
// Its headers are included at the top of TextureManager.cpp.

// Loads a named texture, optionally replacing tex and using the missing-texture fallback.
// Searches global then level-local paths; without fallback, a missing path returns null. Returns
// tex (or a new texture when tex is null) with the file's image on the GPU; a file that cannot be
// loaded leaves tex without an image and returns it, null when tex was null.
EngineTexture* TextureManager::loadTextureFromFile(const std::string& name, EngineTexture* tex,
                                                   bool skipChangeWatch, bool useFallback)
{
    namespace vk = ::rendvk;
    const bool cpu = (tex ? tex->pool : m_managedTextures) == 2;   // system memory: a CPU image
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();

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
        static_cast<io::IFileChangeManager*>(static_cast<void*>(::dice::hfe::fileChangeManager))
            ->addListener(reinterpret_cast<io::IFileChangeListener*>(this), path, 8);
    }

    m_loadingFileName = prefixedName;

    vk::gfx::Device* const device = vk::device();
    if (!device)
    {
        vk::texture::logSkipped(path.c_str(), "no graphics device yet");
        m_loadingFileName = "";
        return tex;
    }

    ::renddx9abi::EngineStream stream;
    stream.open(path, 2, 0, 0);

    vk::texture::DdsInfo dds;
    const char* why = "";
    bool readable;
    {
        unsigned char header[128];
        ::memset(header, 0, sizeof(header));
        const unsigned int fileSize = static_cast<unsigned int>(stream.getSize());
        stream.read(header, fileSize < sizeof(header) ? fileSize : sizeof(header));
        readable = vk::texture::readDdsHeader(header, fileSize, dds, why);
    }
    vk::gfx::Format gpuFormat = vk::gfx::Format::undefined;
    vk::gfx::Swizzle swizzle;
    if (readable && !vk::texture::loadFormat(dds.format, gpuFormat, swizzle))
    {
        readable = false;
        why = dds.format == vk::texture::d3dR8G8B8 ? "24-bit R8G8B8, which D3D9 refuses too"
                                                  : "a format with no GPU format";
    }
    if (!readable)
    {
        stream.close();
        vk::texture::logSkipped(path.c_str(), why);
        m_loadingFileName = "";
        return tex;
    }

    D3DXIMAGE_INFO info;
    ::memset(&info, 0, sizeof(info));
    info.Width = dds.width;
    info.Height = dds.height;
    info.Depth = dds.depth;
    info.MipLevels = dds.mipLevels;
    info.Format = static_cast<D3DFORMAT>(dds.format);
    info.ResourceType = static_cast<D3DRESOURCETYPE>(dds.resourceType);
    info.ImageFileFormat = D3DXIFF_DDS;
    const D3DXIMAGE_INFO originalInfo = info;

    int mipSkip = 0;
    {
        int cls;
        if (tex && (cls = tex->mipClassIndex, m_mipClasses[cls].enabled))
            mipSkip = m_mipClasses[cls].value;
        else if (cls = m_defaultMipClass, m_mipClasses[cls].enabled)
            mipSkip = m_mipClasses[cls].value;
    }
    seekPastHeaderAndSkippedMips(stream, info, mipSkip);

    const bool cube = info.ResourceType == D3DRTYPE_CUBETEXTURE;
    const bool volume = info.ResourceType == D3DRTYPE_VOLUMETEXTURE;
    const unsigned int fileMips = info.MipLevels;           // the cube's levels in the file
    if (cube && deviceCapsPixelShaderMajor() < 2)
        info.MipLevels = 1;

    vk::gfx::TextureDesc desc;
    desc.type = cube ? vk::gfx::TextureType::cube
                     : volume ? vk::gfx::TextureType::tex3D : vk::gfx::TextureType::tex2D;
    desc.format = gpuFormat;
    // copySource: a lock reads a level back (textureLockGpu).
    desc.usage = vk::gfx::TextureUsage::sampled | vk::gfx::TextureUsage::copySource;
    desc.width = info.Width;
    desc.height = cube ? info.Width : info.Height;
    desc.depth = volume ? info.Depth : 1;
    desc.mipLevels = info.MipLevels;
    desc.layers = cube ? 6 : 1;
    desc.swizzle = swizzle;
    desc.name = path.c_str();
    const vk::gfx::Texture gpu = cpu ? vk::gfx::Texture() : device->createTexture(desc);
    if (!cpu && !gpu)
    {
        stream.close();
        vk::texture::logSkipped(path.c_str(), "the GPU texture could not be made");
        m_loadingFileName = "";
        return tex;
    }

    // One level: `readBytes` read from the file as the D3D9 load reads it (none for a level it
    // leaves unread), the level's GPU size uploaded, zeros past what was read. An expanded format's
    // texels are read in the file's 16 bits and widened. A CPU image takes the levels in turn, in
    // the file's format, cut or zero-filled to each level's size.
    const int bpp = bitsPerPixel(info.Format);
    const bool expand = vk::texture::expandsTo8(dds.format);
    std::vector<unsigned char> level, packed, cpuLevels;
    uint64_t uploaded = 0;
    auto putLevel = [&](unsigned int mip, unsigned int layer, unsigned int readBytes) {
        const unsigned int w = std::max(desc.width >> mip, 1u);
        const unsigned int h = std::max(desc.height >> mip, 1u);
        const unsigned int d = volume ? std::max(desc.depth >> mip, 1u) : 1u;
        if (cpu)
        {
            const uint64_t levelBytes = vk::texture::cpuLevelBytes(dds.format, w, h, d);
            level.assign(static_cast<size_t>(std::max<uint64_t>(levelBytes, readBytes)), 0);
            if (readBytes)
                stream.read(level.data(), readBytes);
            cpuLevels.insert(cpuLevels.end(), level.begin(), level.begin() + static_cast<size_t>(levelBytes));
            uploaded += levelBytes;
            return;
        }
        const uint64_t gpuBytes = vk::texture::mipBytes(gpuFormat, w, h, d);
        if (expand)
        {
            const size_t texels = static_cast<size_t>(w) * h * d;
            packed.assign(std::max<size_t>(texels * 2u, readBytes), 0);
            if (readBytes)
                stream.read(packed.data(), readBytes);
            level.assign(static_cast<size_t>(gpuBytes), 0);
            vk::texture::expand16(dds.format, packed.data(), texels, level.data());
        }
        else
        {
            level.assign(static_cast<size_t>(std::max<uint64_t>(gpuBytes, readBytes)), 0);
            if (readBytes)
                stream.read(level.data(), readBytes);
        }
        device->upload(gpu, mip, layer, level.data());
        uploaded += gpuBytes;
    };

    if (cube)
    {
        for (int face = 0; face < 6; ++face)
        {
            for (unsigned int mip = 0; mip < fileMips; ++mip)
            {
                unsigned int edge = info.Width >> mip;
                if (static_cast<int>(edge) < 4)
                    edge = 4;
                const int bytes = static_cast<int>(bpp * edge * edge) / 8;
                if (mip < info.MipLevels)
                    putLevel(mip, static_cast<unsigned int>(face), static_cast<unsigned int>(bytes));
                else
                    stream.seek(1, bytes);
            }
        }
    }
    else
    {
        for (unsigned int mip = 0; mip < info.MipLevels; ++mip)
        {
            int w = static_cast<int>(info.Width >> mip);  if (w < 1) w = 1;
            int h = static_cast<int>(info.Height >> mip); if (h < 1) h = 1;
            int d = static_cast<int>(info.Depth >> mip);  if (d < 1) d = 1;
            if (volume)
                putLevel(mip, 0, static_cast<unsigned int>(bpp * w * h * d / 8));
            else if (w >= m_smallestMipSide && h >= m_smallestMipSide)
                putLevel(mip, 0, static_cast<unsigned int>(bpp * w * h / 8));
            else
                putLevel(mip, 0, 0);
        }
    }

    stream.close();

    if (!tex)
    {
        void* storage = ::renddx9abi::engineAlloc(sizeof(EngineTexture));   // retail: 0x7C
        tex = storage ? textureCtor(storage) : 0;
        if (!tex)
        {
            if (gpu)
                device->destroy(gpu);
            m_loadingFileName = "";
            return 0;
        }
    }
    unsigned int created[7];
    created[0] = info.Width;
    created[1] = cube ? info.Width : info.Height;
    created[2] = volume ? info.Depth : 1;
    created[3] = info.MipLevels;
    created[4] = static_cast<unsigned int>(info.Format);
    created[5] = static_cast<unsigned int>(info.ResourceType);
    created[6] = 0x7FFFFFFF;
    if (cpu)
        vk::texture::attachCpu(tex, cpuLevels, created);
    else
        vk::texture::attach(tex, gpu, created);
    textureSetFileInfo(tex, &originalInfo);
    m_loadingFileName = "";

    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    vk::texture::countLoad(uploaded, seconds);
    unsigned int loads;
    uint64_t totalBytes;
    double totalSeconds;
    vk::texture::loadTotals(loads, totalBytes, totalSeconds);
    ::renddx9abi::logf("TextureManager: loaded \"%s\" -> 0x%08X  %ux%ux%u fmt=%u type=%u mips=%u "
                       "(file had %u) skip=%d %s=%llu bytes; totals %u textures, %.1f MB, %.2f s",
                       path.c_str(), ::renddx9abi::addr(tex), info.Width, info.Height, info.Depth,
                       info.Format, info.ResourceType, info.MipLevels, originalInfo.MipLevels, mipSkip,
                       cpu ? "cpu" : "gpu", static_cast<unsigned long long>(uploaded), loads,
                       static_cast<double>(totalBytes) / (1024.0 * 1024.0), totalSeconds);
    return tex;
}
