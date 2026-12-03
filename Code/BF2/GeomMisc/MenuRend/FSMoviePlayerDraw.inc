// The FSMoviePlayer draw call and its quad buffer's calls, moved out of FSMoviePlayer.cpp unchanged
// and included by it after the class, so that the rend-rewrite Vulkan build can include its own draw
// half (Code/RendVk/Movie/FSMoviePlayerDraw.inc) in their place. Not a translation unit of its own.

void* movieQuadCreate()
{
    const int previousPool = dx9rend::bufferManagerSwapPool(1);
    void* vertexBuffer = dx9rend::bufferManagerCreateVertexBuffer(4, 24, 8, "VB");
    dx9rend::bufferManagerSwapPool(previousPool);
    return vertexBuffer;
}
void* movieQuadLock(void* vertexBuffer)
{
    return dx9rend::vertexBufferLock(vertexBuffer, 0, 0, 0);
}
void movieQuadUnlock(void* vertexBuffer)
{
    dx9rend::vertexBufferUnlock(vertexBuffer);
}
void movieQuadRelease(void* vertexBuffer)
{
    dx9rend::vertexBufferRelease(vertexBuffer);
}

// Decodes only when Video's clock is ready, renders the current frame, and presents.
// The effect texture is unbound after drawing so it does not keep the movie alive.
// PE 0x100A2300 (clear colour {255, 0, 0}, the identity from Mat4::getIdentity 0x100791E0).
void FSMoviePlayer::drawFrame()
{
    const unsigned int clearRgb[] = {255, 0, 0};
    if (dx9rend::rendererBeginScene(clearRgb, true))
    {
        dx9rend::stateManagerPush();
        static const float identity[] = {
            1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1
        };
        m_paramTransform->setValue(identity, 0);
        videoDoFrame(m_video);

        ID3DXEffect* fx = static_cast<ID3DXEffect*>(dx9rend::effectD3dxHandle(m_effect));
        fx->SetTexture(::renddx9abi::d3dxHandle(m_paramTexture->getD3DXParam()),
                       static_cast<IDirect3DBaseTexture9*>(videoTargetD3DTexture(m_videoTarget)));
        dx9rend::vertexBufferBindStream(m_vertexBuffer, 0);
        dx9rend::vertexDeclarationBind(m_vertexDeclaration);
        dx9rend::effectBegin(m_effect);
        dx9rend::effectBeginPass(m_effect, 0);
        dx9rend::rendererDrawPrimitive(2, D3DPT_TRIANGLEFAN, 0);
        dx9rend::effectEnd(m_effect);
        dx9rend::stateManagerPop();

        fx = static_cast<ID3DXEffect*>(dx9rend::effectD3dxHandle(m_effect));
        fx->SetTexture(::renddx9abi::d3dxHandle(m_paramTexture->getD3DXParam()), 0);
        dx9rend::rendererEndScene();
    }
    dx9rend::rendererPresent(2);
}
