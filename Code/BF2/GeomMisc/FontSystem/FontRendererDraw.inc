// The FontRenderer draw calls and its buffer and texture seams, moved out of SwiffFont.cpp unchanged
// and included by it after the class, so that the rend-rewrite Vulkan build can include its own draw
// half (Code/RendVk/Font/FontRendererDraw.inc) in their place. Not a translation unit of its own.

// The buffer manager's calls, as the renderer's bodies make them.
int fontBufferSwapPool(int pool)
{
    return dx9rend::bufferManagerSwapPool(pool);
}
void* fontBufferCreate(unsigned int count, unsigned int stride, unsigned int usage, const char* name)
{
    return dx9rend::bufferManagerCreateVertexBuffer(count, stride, usage, name);
}
void* fontBufferLock(void* vb, unsigned int first, unsigned int count, unsigned int flags)
{
    return dx9rend::vertexBufferLock(vb, first, count, flags);
}
void fontBufferUnlock(void* vb)
{
    dx9rend::vertexBufferUnlock(vb);
}
void fontBufferRemove(void* vb)
{
    dx9rend::bufferManagerRemoveVertexBuffer(vb);
}
void fontBufferRelease(void* vb)
{
    dx9rend::vertexBufferRelease(vb);
}

// endFrame's TEXTURE unbind.
void fontUnbindTexture(void* effect, void* paramTexture)
{
    fxSetTexture(dx9rend::effectD3dxHandle(effect), paramGetHandle(paramTexture), 0);
}

// PE 0x100A19C0
void FontRenderer::drawSelection(const float* matrix)
{
    using namespace dx9rend;
    flush();
    static_cast<ShaderParameter*>(m_paramTransform)->setValue(matrix, 0);
    const float color[4] = {0.0f, 0.0f, 0.0f, 0.3f};
    static_cast<ShaderParameter*>(m_paramDiffuse)->setValue(color, 0);
    effectSetTechniqueRecord(m_effect, m_tech[2]);
    vertexBufferBindStream(m_selVb, 0);
    vertexDeclarationBind(m_selDecl);
    effectBegin(m_effect);
    effectBeginPass(m_effect, 0);
    rendererDrawPrimitive(2, 5, 0);
    effectEnd(m_effect);
}

// PE 0x100A15A0. Draws the queued run as one triangle list from m_start, then starts the next run
// where this one ended. The single pass is not closed with EndPass.
void FontRenderer::flush()
{
    using namespace dx9rend;
    if (!m_count)
        return;
    effectSetTechniqueRecord(m_effect, m_tech[m_techIndex]);
    fxSetTexture(effectD3dxHandle(m_effect), paramGetHandle(m_paramTexture),
                 engineTextureD3D(m_texture));
    if (m_locked)
    {
        vertexBufferUnlock(m_vb[m_vbIndex]);
        m_locked = 0;
    }
    vertexBufferBindStream(m_vb[m_vbIndex], 0);
    vertexDeclarationBind(m_decl);
    effectBegin(m_effect);
    effectBeginPass(m_effect, 0);
    rendererDrawPrimitive(m_count / 3, 4 /* D3DPT_TRIANGLELIST */, m_start);
    effectEnd(m_effect);
    m_count = 0;
    m_start = m_cursor;
}
