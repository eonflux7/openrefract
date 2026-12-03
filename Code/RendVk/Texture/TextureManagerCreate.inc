// rend-rewrite M6.16: TextureManager::create2DOrVolumeTexture and createCubeTexture in the Vulkan
// build. Included by Code/BF2/RendDX9/TextureManager.cpp in place of RendDX9/TextureManagerCreate.inc,
// so it sees the class and the unit's helpers. Not a translation unit of its own.
//
// A code-made texture gets a zeroed image of its own (texture::makeImage): a GPU texture for the
// default and managed pools, a CPU image for the system-memory pool, which D3D9 keeps in CPU memory
// and the GPU never samples. The bodies keep the D3D9 versions' choices: the device-reset arm
// (recreateFromStored) makes the image from the wrapper's own description, the pool is the
// manager's managed flag (the wrapper's in the reset arm), the description written into the wrapper
// is the caller's, and the 2D body allocates the wrapper after the image can be made, the cube body
// before. Out-of-memory retries have no counterpart. A render-target or depth-stencil texture is
// logged once and refused (null), since nothing in the Vulkan build draws into a retail target; the
// light manager's shadow targets, the only such textures a script reaches, are not made here
// (Geom/XpLightManager.cpp). A format with no GPU format is refused as D3D9 refuses one, with the
// 24-bit diagnostic for R8G8B8.

namespace {

// Logs a refused creation once per reason and format.
void logRefusedTexture(const char* what, unsigned int format, unsigned int usage, const std::string& origin)
{
    static std::set<std::pair<std::string, unsigned int> > logged;
    if (!logged.insert(std::make_pair(std::string(what), format)).second)
        return;
    std::fprintf(stderr, "[rend-vk] code-made texture refused: %s (format %u, usage 0x%X, origin \"%s\")\n",
                 what, format, usage, origin.c_str());
    std::fflush(stderr);
}

} // namespace

// Creates or recreates a 2D or volume texture; null for a render target, a depth stencil or a
// format with no GPU format.
EngineTexture* TextureManager::create2DOrVolumeTexture(unsigned int w, unsigned int h,
                                                       unsigned int depth, unsigned int format,
                                                       unsigned int mips, unsigned int usage,
                                                       EngineTexture* tex)
{
    namespace vk = ::rendvk;
    vk::texture::ImageDesc image;
    if (tex && tex->recreateFromStored)
    {
        // The device-reset arm: every parameter from the wrapper.
        image.width = tex->width;
        image.height = tex->height;
        image.depth = tex->depth <= 1 ? 1u : tex->depth;
        image.mipLevels = tex->mipLevels;
        image.d3dFormat = tex->format;
        image.pool = tex->pool;
    }
    else
    {
        image.width = w;
        image.height = h;
        image.depth = static_cast<int>(depth) <= 1 ? 1u : depth;
        image.mipLevels = mips;
        image.d3dFormat = format;
        image.pool = m_managedTextures;
    }
    image.resourceType = image.depth <= 1 ? 3u : 4u;
    image.name = m_originLabel.c_str();

    if (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL))
    {
        logRefusedTexture(usage & D3DUSAGE_DEPTHSTENCIL ? "a depth-stencil texture" : "a render target",
                          image.d3dFormat, usage, m_originLabel);
        return 0;
    }
    if (!vk::texture::canMake(image.d3dFormat))
    {
        if (format == 20)
            ::renddx9abi::logf("TextureManager.cpp:460: Texture %s is a 24-bit texture, this "
                               "format is not supported. Please fix content.",
                               m_originLabel.c_str());
        logRefusedTexture("a format with no GPU format", image.d3dFormat, usage, m_originLabel);
        return 0;
    }

    if (!tex)
    {
        void* storage = ::renddx9abi::engineAlloc(sizeof(EngineTexture));   // retail: 0x7C
        tex = storage ? textureCtor(storage) : 0;
        if (!tex)
            return 0;
    }

    unsigned int desc[7];
    desc[0] = w; desc[1] = h; desc[2] = depth; desc[3] = mips; desc[4] = format;
    desc[5] = image.resourceType;
    desc[6] = 0x7FFFFFFF;
    if (!vk::texture::makeImage(tex, image, desc))
    {
        logRefusedTexture("the GPU texture could not be made", image.d3dFormat, usage, m_originLabel);
        return 0;
    }
    return tex;
}

// Creates a cube texture; null for a render target, a depth stencil or a format with no GPU format.
EngineTexture* TextureManager::createCubeTexture(unsigned int w, unsigned int format,
                                                 unsigned int mips, unsigned int usage,
                                                 EngineTexture* tex)
{
    namespace vk = ::rendvk;
    if (!tex)
    {
        void* storage = ::renddx9abi::engineAlloc(sizeof(EngineTexture));   // retail: 0x7C
        tex = storage ? textureCtor(storage) : 0;
    }

    if (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL))
    {
        logRefusedTexture(usage & D3DUSAGE_DEPTHSTENCIL ? "a depth-stencil cube" : "a render-target cube",
                          format, usage, m_originLabel);
        return 0;
    }
    vk::texture::ImageDesc image;
    image.width = w;
    image.height = w;
    image.mipLevels = mips;
    image.d3dFormat = format;
    image.resourceType = 5;
    image.pool = m_managedTextures;
    image.name = m_originLabel.c_str();
    unsigned int desc[7];
    desc[0] = w; desc[1] = w; desc[2] = 1; desc[3] = mips; desc[4] = format;
    desc[5] = 5;                                           // D3DRTYPE_CUBETEXTURE
    desc[6] = 0x7FFFFFFF;
    if (!tex || !vk::texture::canMake(format) || !vk::texture::makeImage(tex, image, desc))
    {
        logRefusedTexture("a cube with no GPU format, or one that could not be made", format, usage,
                          m_originLabel);
        return 0;
    }
    return tex;
}
