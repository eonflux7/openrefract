// rend-rewrite M6.16: SwiffRender's textures in the Vulkan build. Included by
// Code/BF2/Geom/SwiffRender.cpp in place of its SwiffRenderTextures.inc; not a translation unit of
// its own.
//
// A Swiff texture is a SwiffImageObject: a reference-counted holder of a gfx::Texture, which the
// registry's records keep as their IUnknown exactly as they keep a D3D9 texture (recordInit AddRefs
// it, the record's last Release destroys it). Files are decoded by texture::decodeImage (PNG, JPEG,
// TGA, BMP, DDS) where D3DX decoded them; the upload slots' A8 and A8R8G8B8 images are uploaded as
// they are. Each texture has one level: D3DX made a full chain, but every Swiff draw samples the
// first level only (Swiff/SwiffRenderDraw.inc).

class SwiffImageObject : public IUnknown
{
public:
    SwiffImageObject(unsigned int width, unsigned int height) : m_width(width), m_height(height) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override
    {
        if (out)
            *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_references; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG remaining = --m_references;
        if (!remaining)
        {
            if (m_texture)
                if (::rendvk::gfx::Device* const device = ::rendvk::device())
                    device->destroy(m_texture);
            delete this;
        }
        return remaining;
    }

    unsigned int width() const { return m_width; }
    unsigned int height() const { return m_height; }
    ::rendvk::gfx::Texture texture() const { return m_texture; }
    void setTexture(::rendvk::gfx::Texture texture) { m_texture = texture; }

private:
    ~SwiffImageObject() = default;

    ULONG m_references = 1;
    unsigned int m_width;
    unsigned int m_height;
    ::rendvk::gfx::Texture m_texture;
};

typedef SwiffImageObject* SwiffImage;

// The GPU texture a registry record's texture holds; null for a record without one.
inline ::rendvk::gfx::Texture swiffImageTexture(IUnknown* texture)
{
    return texture ? static_cast<SwiffImageObject*>(texture)->texture() : ::rendvk::gfx::Texture();
}

// Logs an image Swiff could not load, the first few of them, with the reason.
inline void swiffLogUnloaded(const std::string& path, const char* why)
{
    static unsigned int unloaded = 0;
    if (++unloaded <= 16)
    {
        std::fprintf(stderr, "[rend-vk] Swiff image %s not loaded: %s\n", path.c_str(), why);
        std::fflush(stderr);
    }
}

// The file arm: the decoded image's size in `info` (as D3DX describes the file) and a texture of its
// first level. Returns 0, or E_FAIL for a file that cannot be decoded or uploaded.
inline HRESULT swiffImageFromFile(void* /*device*/, const void* bytes, unsigned int size,
                                  const std::string& path, D3DXIMAGE_INFO& info, SwiffImage& texture)
{
    ::rendvk::texture::DecodedImage image;
    const char* why = "";
    if (!::rendvk::texture::decodeImage(bytes, size, image, why))
    {
        swiffLogUnloaded(path, why);
        return E_FAIL;
    }
    const ::rendvk::gfx::Texture gpu = ::rendvk::texture::createImage2D(
        image.width, image.height, image.d3dFormat, image.pixels.data(), image.rowPitch, "Swiff image");
    if (!gpu)
    {
        swiffLogUnloaded(path, "the GPU texture could not be made");
        return E_FAIL;
    }
    std::memset(&info, 0, sizeof(info));
    info.Width = image.width;
    info.Height = image.height;
    info.Depth = 1;
    info.MipLevels = 1;
    info.Format = static_cast<D3DFORMAT>(image.d3dFormat);
    info.ResourceType = D3DRTYPE_TEXTURE;
    texture = new SwiffImageObject(image.width, image.height);
    texture->setTexture(gpu);
    return 0;
}

inline void swiffImageDescribe(SwiffImage)
{
}

// The upload slots' texture; its image comes with swiffImageLoad.
inline SwiffImage swiffImageCreate(unsigned int w, unsigned int h, D3DFORMAT format)
{
    if (!w || !h || !::rendvk::texture::canMake(static_cast<uint32_t>(format)))
        return 0;
    return new SwiffImageObject(w, h);
}

// Uploads `data` (rows `pitch` bytes apart, of `format`) as the texture's image. On a refusal the
// texture is released and false returned.
inline bool swiffImageLoad(SwiffImage t, D3DFORMAT format, const void* data, unsigned int pitch,
                           const RECT&)
{
    const ::rendvk::gfx::Texture gpu = ::rendvk::texture::createImage2D(
        t->width(), t->height(), static_cast<uint32_t>(format), data, pitch, "Swiff upload");
    if (!gpu)
    {
        swiffLogUnloaded("(an upload slot's image)", "its GPU texture could not be made");
        t->Release();
        return false;
    }
    t->setTexture(gpu);
    return true;
}
