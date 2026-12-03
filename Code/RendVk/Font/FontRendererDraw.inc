// rend-rewrite M1.6: the Vulkan draw half of FontRenderer. Included by
// Code/BF2/GeomMisc/FontSystem/SwiffFont.cpp after the FontRenderer class in place of
// GeomMisc/FontSystem/FontRendererDraw.inc, so it sees the class and the unit's private helpers.
// Not a translation unit of its own.
//
// Since M6.15 the renderer touches no D3D9 state and no effect. Its buffers are CPU memory
// (draw2d::CpuBuffer): the shipped lock and unlock calls stay where they are, a lock returning the
// memory from its first vertex, so the run logic that reuses vertices written in an earlier frame
// (SwiffFontObject::drawRun) works as it did. flush and drawSelection record their draw through the
// 2D helper (Code/RendVk/Draw2D/Draw2D.h) with the state Font.fx's techniques set: alpha blending,
// no alpha test. Depth and culling, which the techniques leave to whoever drew before, are off, as
// every caller (Swiff's display, the HUD, the console) leaves them. The texture is the page the
// renderer holds (m_texture), on the GPU through texture::of (M2.5).

namespace fontvk {

static_assert(sizeof(FontVertex) == sizeof(::rendvk::draw2d::Vertex) &&
                  offsetof(FontVertex, color) == offsetof(::rendvk::draw2d::Vertex, colour) &&
                  offsetof(FontVertex, u) == offsetof(::rendvk::draw2d::Vertex, u),
              "the FONT_VBS vertex is the helper's vertex");

::rendvk::draw2d::CpuBuffer* buffer(void* vb)
{
    return static_cast<::rendvk::draw2d::CpuBuffer*>(vb);
}

// Font.fx's pass state, shared by the three techniques.
void passState(::rendvk::draw2d::Draw& d)
{
    d.name = "font";
    d.blend = ::rendvk::draw2d::alphaBlend();
}

} // namespace fontvk

// The buffer manager's calls, on CPU memory. The pool is the buffer manager's; nothing here has one.
int fontBufferSwapPool(int pool)
{
    return pool;
}
void* fontBufferCreate(unsigned int count, unsigned int stride, unsigned int, const char*)
{
    return new ::rendvk::draw2d::CpuBuffer(count, stride);
}
void* fontBufferLock(void* vb, unsigned int first, unsigned int, unsigned int)
{
    return vb ? fontvk::buffer(vb)->at(first) : 0;
}
void fontBufferUnlock(void*)
{
}
void fontBufferRemove(void*)
{
}
void fontBufferRelease(void* vb)
{
    delete fontvk::buffer(vb);
}

// endFrame's TEXTURE unbind: the helper's draws name their texture, so nothing stays bound.
void fontUnbindTexture(void*, void*)
{
}

// PE 0x100A19C0, with the draw through the 2D helper. VSSelectionQuad: the quad's positions through
// the matrix, the colour (0, 0, 0, 0.3) the fixed-function stage selects.
void FontRenderer::drawSelection(const float* matrix)
{
    using namespace ::rendvk;
    flush();
    const float* p = static_cast<const float*>(fontBufferLock(m_selVb, 0, 4, 0x10));
    if (!p)
        return;
    draw2d::Vertex quad[4];
    for (unsigned int i = 0; i < 4; ++i)
    {
        quad[i].x = p[3 * i];
        quad[i].y = p[3 * i + 1];
        quad[i].z = p[3 * i + 2];
        quad[i].colour = 0;
        quad[i].u = quad[i].v = 0.0f;
    }
    draw2d::Draw d;
    fontvk::passState(d);
    d.topology = gfx::Topology::triangleStrip;
    d.vertices = quad;
    d.vertexCount = 4;
    d.flags = 0;
    d.transform = matrix;
    d.colour[0] = d.colour[1] = d.colour[2] = 0.0f;
    d.colour[3] = 0.3f;
    draw2d::draw(d);
}

// PE 0x100A15A0, with the draw through the 2D helper. VSRegular: the positions as they are, the
// vertex colour; PSRegular(Scaled): the page times the colour, clamped, point (Regular) or linear
// (RegularScaled), no mips. DrawPrimitive's m_count / 3 triangles: whole triangles only.
void FontRenderer::flush()
{
    using namespace ::rendvk;
    if (!m_count)
        return;
    if (m_locked)
    {
        fontBufferUnlock(m_vb[m_vbIndex]);
        m_locked = 0;
    }
    const unsigned int count = m_count / 3 * 3;
    const void* vertices = fontBufferLock(m_vb[m_vbIndex], m_start, count, 0x10);
    if (vertices && count && m_start + count <= kFontRingVertices)
    {
        draw2d::Draw d;
        fontvk::passState(d);
        d.topology = gfx::Topology::triangleList;
        d.vertices = static_cast<const draw2d::Vertex*>(vertices);
        d.vertexCount = count;
        d.flags = draw2d::kVertexColour | draw2d::kTexture;
        d.gpuTexture = texture::of(static_cast<const dx9rend::EngineTexture*>(m_texture));
        const gfx::Filter filter = m_techIndex == 0 ? gfx::Filter::nearest : gfx::Filter::linear;
        d.sampler.magFilter = d.sampler.minFilter = filter;
        d.sampler.mipFilter = gfx::MipFilter::none;
        d.sampler.addressU = d.sampler.addressV = gfx::AddressMode::clamp;
        draw2d::draw(d);
    }
    m_count = 0;
    m_start = m_cursor;
}
