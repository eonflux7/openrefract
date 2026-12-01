// rend-rewrite M6.3: the Vulkan draw of QuadDrawer, the in-game HUD's quad batcher. Included by
// Code/BF2/GeomMisc/MenuRend/QuadDrawer.cpp before QuadDrawer::flush, which calls quadvk::draw in
// place of its DrawPrimitive, so it sees the unit's QuadVertex and the Meme texture accessor. Not a
// translation unit of its own.
//
// flush keeps the shipped body: the copy into the dynamic vertex buffer, the state manager's
// bracket, the technique, the parameter upload and the effect's Begin and pass, whose render states
// (blending, the alpha test, the depth test) reach the 2D helper through the stand-in's draw state.
// The draw itself takes what the parameter upload gave the effect from the drawer's own state: the
// batch, the pass (PortedMenuShader.fx's QuadWithTexture: 0 untextured, 1 one texture, 2 the second
// texture's alpha as a mask), the textures and matWORLD * matVIEW * matPROJ, matVIEW being the
// identity.

namespace quadvk {

// The renderer's texture behind a Meme texture, or null.
const ::dice::hfe::dx9rend::EngineTexture* engineTextureOf(const MemeTexture* texture)
{
    return texture ? static_cast<const ::dice::hfe::dx9rend::EngineTexture*>(
                         memeTextureEngineTexture(texture))
                   : nullptr;
}

// Records `count` vertices of `vertices` as triangles with pass `pass` of QuadWithTexture, sampling
// `layer0` (passes 1 and 2) and `layer1` (pass 2).
void draw(const QuadVertex* vertices, unsigned int count, unsigned int pass,
          const MemeTexture* layer0, const MemeTexture* layer1)
{
    using namespace ::rendvk;
    static std::vector<draw2d::LayeredVertex> batch;
    batch.resize(count);
    for (unsigned int i = 0; i < count; ++i)
    {
        const QuadVertex& in = vertices[i];
        draw2d::LayeredVertex& out = batch[i];
        out.x = in.x;
        out.y = in.y;
        out.z = in.z;
        out.colour = draw2d::packColour(in.r, in.g, in.b, in.a);
        out.u = in.u1;
        out.v = in.v1;
        out.u2 = in.u2;
        out.v2 = in.v2;
    }

    // vsFFP: the position times matWORLD (the render view's view matrix) times matPROJ.
    ::dice::hfe::dx9rend::IRenderView* const view = ::dice::hfe::dx9rend::rendererGetRenderView();
    const float* const world = view->getViewMatrixPtr()->m;
    const float* const projection = view->getProjectionMatrixPtr()->m;
    float transform[16];
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column)
        {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += world[row * 4 + k] * projection[k * 4 + column];
            transform[row * 4 + column] = sum;
        }

    draw2d::Draw d;
    d.topology = gfx::Topology::triangleList;
    d.layeredVertices = batch.data();
    d.vertexCount = count;
    d.transform = transform;
    d.flags = draw2d::kVertexColour | draw2d::kDepth;
    if (pass >= 1)
    {
        // psQuadWTexOneTex: the colour times texture 0; linear, mip-mapped, clamped.
        d.flags |= draw2d::kTexture;
        d.gpuTexture = texture::of(engineTextureOf(layer0));
        d.sampler.mipFilter = gfx::MipFilter::linear;
        d.sampler.addressU = d.sampler.addressV = gfx::AddressMode::clamp;
    }
    if (pass == 2)
    {
        // psQuadWTexOneTexMasked: and the alpha times texture 1's at the second coordinates.
        d.layer2 = draw2d::Layer2::maskAlpha;
        d.gpuTexture2 = texture::of(engineTextureOf(layer1));
    }
    // As the renderer's draw wrappers do before the device draw: issue the state manager's deferred
    // states (the pass's render states, the targets) so the helper sees them.
    ::dice::hfe::dx9rend::stateManagerPreDrawApply();
    draw2d::draw(d);
}

} // namespace quadvk
