// rend-rewrite M1.8: the Vulkan draw half of FSMoviePlayer, the full-screen intro movies. Included
// by Code/BF2/GeomMisc/MenuRend/FSMoviePlayer.cpp after the class in place of
// GeomMisc/MenuRend/FSMoviePlayerDraw.inc. Not a translation unit of its own.
//
// Since M6.15 the player touches no D3D9 state and no effect parameter: the quad is CPU memory
// (draw2d::CpuBuffer), and drawFrame records it through the 2D helper (Code/RendVk/Draw2D/Draw2D.h)
// with the state of LoadingScreen.fx's Screen technique - no blending, alpha test or stencil, no
// culling. Depth, which the technique leaves alone, keeps D3D9's defaults for a device with a depth
// buffer (test and write, less or equal), as nothing before the intro movies changes them. The movie
// texture reaches the GPU through the texture bridge, which uploads the frame Video has just written.

void* movieQuadCreate()
{
    return new ::rendvk::draw2d::CpuBuffer(4, 24);
}
void* movieQuadLock(void* vertexBuffer)
{
    return static_cast<::rendvk::draw2d::CpuBuffer*>(vertexBuffer)->at(0);
}
void movieQuadUnlock(void*)
{
}
void movieQuadRelease(void* vertexBuffer)
{
    delete static_cast<::rendvk::draw2d::CpuBuffer*>(vertexBuffer);
}

// PE 0x100A2300, with the draw through the 2D helper. VSScreen: positions as they are; the
// fixed-function stage modulates the texture by the vertex colour, alpha from the vertex colour (the
// X8R8G8B8 movie reads alpha 1); linear, wrapping.
void FSMoviePlayer::drawFrame()
{
    using namespace ::rendvk;
    const unsigned int clearRgb[] = {255, 0, 0};
    if (dx9rend::rendererBeginScene(clearRgb, true))
    {
        videoDoFrame(m_video);
        const draw2d::Vertex* fan =
            static_cast<const draw2d::Vertex*>(static_cast<draw2d::CpuBuffer*>(m_vertexBuffer)->at(0));
        // The fan 0, 1, 2, 3 as the strip 0, 1, 3, 2: the helper has no fans.
        const draw2d::Vertex strip[4] = {fan[0], fan[1], fan[3], fan[2]};
        draw2d::Draw d;
        d.name = "movie";
        d.topology = gfx::Topology::triangleStrip;
        d.vertices = strip;
        d.vertexCount = 4;
        d.flags = draw2d::kVertexColour | draw2d::kTexture;
        d.gpuTexture = videoTargetGpuTexture(m_videoTarget);
        d.sampler.mipFilter = gfx::MipFilter::linear;
        d.depthTest = true;
        d.depthWrite = true;
        d.depthCompare = gfx::CompareOp::lessEqual;
        draw2d::draw(d);
        dx9rend::rendererEndScene();
    }
    dx9rend::rendererPresent(2);
}
