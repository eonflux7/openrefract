// rend-rewrite M6.16: VideoTarget's frame in the Vulkan build. Included by
// Code/BF2/GeomMisc/MenuRend/Video.cpp in place of its VideoTarget.inc; not a translation unit of
// its own.
//
// The frame is a one-level X8R8G8B8 GPU texture (texture::createImage2D), as the D3D9 body creates
// it. Bink copies each frame whole into CPU memory of the frame's size, rows tightly packed, which is
// then uploaded: the D3D9 body's lock of a discarded dynamic texture, without the lock. The GPU
// texture outlives a device reset (the screen's reset keeps resources), so the device-loss listener
// has nothing to release or recreate; the frame shows the last copy until the next.

// Releases the previous frame, then makes the new one's texture and memory; false if the texture
// cannot be made.
bool VideoTarget::create(unsigned int w, unsigned int h)
{
    destroyTexture();
    m_gpuTexture = ::rendvk::texture::createImage2D(w, h, D3DFMT_X8R8G8B8, nullptr, 0, "movie frame");
    if (!m_gpuTexture)
        return false;
    m_dynamic = 1;
    m_frame = static_cast<unsigned char*>(::operator new(static_cast<size_t>(w) * h * 4u));
    ::memset(&m_desc, 0, sizeof(m_desc));
    m_desc.Format = D3DFMT_X8R8G8B8;
    m_desc.Type = D3DRTYPE_SURFACE;
    m_desc.Pool = D3DPOOL_DEFAULT;
    m_desc.Usage = D3DUSAGE_DYNAMIC;
    m_desc.Width = w;
    m_desc.Height = h;
    return true;
}

#if BF2_VIDEO_BINK
// Bink's copy of the whole frame as 32-bit bgra (destheight the frame's, as shipped), uploaded.
void VideoTarget::copyFrame(::renddx9abi::HBINK hbink)
{
    if (!m_frame)
        return;
    ::renddx9abi::BinkCopyToBuffer(hbink, m_frame, m_desc.Width * 4u, m_desc.Height, 0, 0,
                                   ::renddx9abi::BINK_COPYALL | ::renddx9abi::BINK_SURFACE_32BGRA);
    if (::rendvk::gfx::Device* const device = ::rendvk::device())
    {
        device->upload(m_gpuTexture, 0, 0, m_frame);
        ::rendvk::texture::countUpload(::rendvk::texture::Upload::frame,
                                       static_cast<uint64_t>(m_desc.Width) * m_desc.Height * 4u);
    }
}
#endif

void VideoTarget::destroyTexture()
{
    if (m_gpuTexture)
        if (::rendvk::gfx::Device* const device = ::rendvk::device())
            device->destroy(m_gpuTexture);
    m_gpuTexture = ::rendvk::gfx::Texture();
    ::operator delete(m_frame);
    m_frame = nullptr;
}

void VideoTarget::onDeviceLost()
{
}

void VideoTarget::onDeviceReset()
{
}
