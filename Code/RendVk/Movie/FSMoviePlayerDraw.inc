// rend-rewrite M1.8: the Vulkan draw half of FSMoviePlayer, the full-screen intro movies. Included
// by Code/BF2/GeomMisc/MenuRend/FSMoviePlayer.cpp after the class in place of
// GeomMisc/MenuRend/FSMoviePlayerDraw.inc. Not a translation unit of its own.
//
// drawFrame keeps the shipped body - the scene with its clear, the state push, the decode, the
// texture binding, the effect's Begin and pass, the present - and records the pass through the 2D
// helper (Code/RendVk/Draw2D/Draw2D.h) instead of DrawPrimitive. The movie texture is read back
// from the effect and reaches the GPU through the texture bridge, which uploads the frame Video
// has just written. The LoadingScreen.fx technique Screen is drawn; any other is logged once and
// skipped.

namespace fsmvk {

// Records pass 0 of the current technique: the quad of `vertexBuffer` (the 4-vertex fan load()
// wrote) with the texture of `paramTexture`.
void drawPass(dx9rend::Effect* effect, dx9rend::ShaderParameter* paramTexture, void* vertexBuffer)
{
    using namespace ::rendvk;
    ID3DXEffect* fx = static_cast<ID3DXEffect*>(dx9rend::effectD3dxHandle(effect));
    if (!fx)
        return;
    D3DXHANDLE technique = fx->GetCurrentTechnique();
    D3DXTECHNIQUE_DESC desc;
    const std::string name =
        technique && SUCCEEDED(fx->GetTechniqueDesc(technique, &desc)) && desc.Name ? desc.Name : "";
    if (name != "Screen")
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            std::fprintf(stderr, "[rend-vk] FSMoviePlayer: technique '%s' is not drawn yet (logged once)\n",
                         name.c_str());
            std::fflush(stderr);
        }
        return;
    }
    const void* mapped = dx9rend::vertexBufferLock(vertexBuffer, 0, 4, 0x10 /* D3DLOCK_READONLY */);
    if (!mapped)
        return;
    // The fan 0, 1, 2, 3 as the strip 0, 1, 3, 2: the helper has no fans.
    const draw2d::Vertex* fan = static_cast<const draw2d::Vertex*>(mapped);
    const draw2d::Vertex strip[4] = {fan[0], fan[1], fan[3], fan[2]};
    dx9rend::vertexBufferUnlock(vertexBuffer);

    // VSScreen: positions as they are; the fixed-function stage modulates the texture by the vertex
    // colour, alpha from the vertex colour (the X8R8G8B8 movie reads alpha 1); linear, wrapping.
    IDirect3DBaseTexture9* texture = nullptr;
    fx->GetTexture(::renddx9abi::d3dxHandle(paramTexture->getD3DXParam()), &texture);
    draw2d::Draw d;
    d.topology = gfx::Topology::triangleStrip;
    d.vertices = strip;
    d.vertexCount = 4;
    d.flags = draw2d::kVertexColour | draw2d::kTexture;
    d.texture = texture;
    d.sampler.mipFilter = gfx::MipFilter::linear;
    // As the renderer's draw wrappers do before the device draw: issue the state manager's deferred
    // states so the helper sees them.
    dx9rend::stateManagerPreDrawApply();
    draw2d::draw(d);
    if (texture)
        texture->Release();
}

} // namespace fsmvk

// PE 0x100A2300, with the draw through the 2D helper.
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
        fsmvk::drawPass(m_effect, m_paramTexture, m_vertexBuffer);
        dx9rend::effectEnd(m_effect);
        dx9rend::stateManagerPop();

        fx = static_cast<ID3DXEffect*>(dx9rend::effectD3dxHandle(m_effect));
        fx->SetTexture(::renddx9abi::d3dxHandle(m_paramTexture->getD3DXParam()), 0);
        dx9rend::rendererEndScene();
    }
    dx9rend::rendererPresent(2);
}
