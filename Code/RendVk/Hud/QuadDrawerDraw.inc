// rend-rewrite M6.3: the Vulkan draw half of QuadDrawer, the in-game HUD's quad batcher. Included by
// Code/BF2/GeomMisc/MenuRend/QuadDrawer.cpp in place of GeomMisc/MenuRend/QuadDrawerDraw.inc, so it
// sees the class and the unit's helpers (QuadVertex, the Meme texture accessor, the enum maps). Not
// a translation unit of its own.
//
// Since M6.15 the drawer touches no D3D9 state, no effect and no vertex buffer. uploadStateParams
// keeps the shipped logic but writes what it gave PortedMenuShader.fx's parameters into the drawer's
// own record (quadvk::State), which, like the effect's parameters, keeps its values between flushes:
// the alpha test and the depth mode are only ever switched on. flush draws the batch straight from
// the drawer's array through the 2D helper (Code/RendVk/Draw2D/Draw2D.h) with the state the pass
// QuadWithTexture sets from those parameters. Culling, which the pass leaves alone, is D3D9's default
// (counter-clockwise faces culled), as every HUD flush finds it. The "Menu" technique's state
// brackets (beginFrame, endFrame) have empty passes and set nothing.

namespace quadvk {

// What uploadStateParams gives the effect, from PortedMenuShader.fx's defaults; D3DBLEND and D3DCMP
// values, as the effect holds them.
struct State
{
    unsigned int pass = 0;                // 0 untextured, 1 one texture, 2 the second as a mask
    const ::dice::hfe::dx9rend::EngineTexture* layer0 = nullptr;
    const ::dice::hfe::dx9rend::EngineTexture* layer1 = nullptr;
    bool alphaBlend = false;
    unsigned int srcBlend = 6;            // D3DBLEND_INVSRCALPHA
    unsigned int destBlend = 5;           // D3DBLEND_SRCALPHA
    bool alphaTest = false;
    unsigned int alphaFunc = 5;           // D3DCMP_GREATER
    unsigned int alphaRef = 0;
    unsigned int zMode = 1;               // D3DZB_TRUE
    unsigned int zFunc = 4;               // D3DCMP_LESSEQUAL
    bool zWrite = true;
    float transform[16] = {};             // matWORLD * matVIEW * matPROJ, matVIEW the identity
};
State g_state;

::rendvk::gfx::BlendFactor blendFactor(unsigned int d3dBlend)
{
    using ::rendvk::gfx::BlendFactor;
    switch (d3dBlend)
    {
    case 1: return BlendFactor::zero;
    case 3: return BlendFactor::srcColour;
    case 4: return BlendFactor::invSrcColour;
    case 5: return BlendFactor::srcAlpha;
    case 6: return BlendFactor::invSrcAlpha;
    case 7: return BlendFactor::dstAlpha;
    case 8: return BlendFactor::invDstAlpha;
    case 9: return BlendFactor::dstColour;
    case 10: return BlendFactor::invDstColour;
    case 11: return BlendFactor::srcAlphaSaturate;
    default: return BlendFactor::one;
    }
}

::rendvk::gfx::CompareOp compareOp(unsigned int d3dCmp)
{
    using ::rendvk::gfx::CompareOp;
    switch (d3dCmp)
    {
    case 1: return CompareOp::never;
    case 2: return CompareOp::less;
    case 3: return CompareOp::equal;
    case 4: return CompareOp::lessEqual;
    case 5: return CompareOp::greater;
    case 6: return CompareOp::notEqual;
    case 7: return CompareOp::greaterEqual;
    default: return CompareOp::always;
    }
}

// The renderer's texture behind a Meme texture, or null.
const ::dice::hfe::dx9rend::EngineTexture* engineTextureOf(const MemeTexture* texture)
{
    return texture ? static_cast<const ::dice::hfe::dx9rend::EngineTexture*>(
                         memeTextureEngineTexture(texture))
                   : nullptr;
}

// Records `count` vertices of `vertices` as triangles with the recorded state.
void draw(const QuadVertex* vertices, unsigned int count)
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

    const State& s = g_state;
    draw2d::Draw d;
    d.name = "quad";
    d.topology = gfx::Topology::triangleList;
    d.layeredVertices = batch.data();
    d.vertexCount = count;
    d.transform = s.transform;  // vsFFP
    d.flags = draw2d::kVertexColour | draw2d::kDepth;
    if (s.pass >= 1)
    {
        // psQuadWTexOneTex: the colour times texture 0; linear, mip-mapped, clamped.
        d.flags |= draw2d::kTexture;
        d.gpuTexture = texture::of(s.layer0);
        d.sampler.mipFilter = gfx::MipFilter::linear;
        d.sampler.addressU = d.sampler.addressV = gfx::AddressMode::clamp;
    }
    if (s.pass == 2)
    {
        // psQuadWTexOneTexMasked: and the alpha times texture 1's at the second coordinates.
        d.layer2 = draw2d::Layer2::maskAlpha;
        d.gpuTexture2 = texture::of(s.layer1);
    }
    if (s.alphaBlend)
    {
        d.blend.enable = true;
        d.blend.srcColour = d.blend.srcAlpha = blendFactor(s.srcBlend);
        d.blend.dstColour = d.blend.dstAlpha = blendFactor(s.destBlend);
    }
    d.cull = gfx::CullMode::back;
    d.alphaTest = s.alphaTest;
    d.alphaCompare = compareOp(s.alphaFunc);
    d.alphaRef = static_cast<uint8_t>(s.alphaRef);
    d.depthTest = s.zMode != 0;
    d.depthWrite = s.zWrite;
    d.depthCompare = compareOp(s.zFunc);
    draw2d::draw(d);
}

} // namespace quadvk

// The drawer needs no vertex buffer: flush draws from its array.
void* quadBufferCreate()
{
    return 0;
}
void quadBufferRelease(void*)
{
}

// +14/+1C (1008AED0/1008AF10): the "Menu" technique's passes set no state.
void QuadDrawer::beginFrame()
{
    m_basePos = 0;
}

// PE 0x1008AF10
void QuadDrawer::endFrame()
{
}

// PE 0x1008B290, into the drawer's record (quadvk::State) in place of the effect's parameters. A
// value of -1 preserves the alpha-test setting; depth -1 selects an always-pass test and disables
// depth writes without changing zmode.
void QuadDrawer::uploadStateParams()
{
    quadvk::State& s = quadvk::g_state;
    void* engineTex = 0;
    if (m_cachedTexture)
        engineTex = memeTextureEngineTexture(m_cachedTexture);

    if (m_cachedTexture && engineTex)
    {
        s.layer0 = static_cast<const dx9rend::EngineTexture*>(engineTex);
        if (m_cachedTexture2)
        {
            s.layer1 = quadvk::engineTextureOf(m_cachedTexture2);
            m_passIndex = 2;
        }
        else
        {
            m_passIndex = 1;
        }
    }
    else
    {
        s.layer0 = nullptr;
        m_passIndex = 0;
    }
    s.pass = m_passIndex;

    s.alphaBlend = m_cachedBlend != 0;
    if (m_cachedBlend)
    {
        s.srcBlend = mapBlendEnum(m_cachedDw08);
        s.destBlend = mapBlendEnum(m_cachedDw0C);
    }

    if (m_cachedDw10 != 0xFFFFFFFFu)
    {
        s.alphaTest = true;
        s.alphaFunc = mapCmpEnum(m_cachedDw10);
        s.alphaRef = m_cachedByte18;
    }

    if (m_cachedDw14 == 0xFFFFFFFFu)
    {
        s.zFunc = 8;  // always
        s.zWrite = false;
    }
    else
    {
        s.zMode = 1;
        s.zFunc = mapCmpEnum(m_cachedDw14);
        s.zWrite = true;
    }

    // matWORLD (the render view's view matrix), matVIEW (the identity), matPROJ: vsFFP's product.
    dx9rend::IRenderView* const view = ::dice::hfe::dx9rend::rendererGetRenderView();
    const float* const world = view->getViewMatrixPtr()->m;
    const float* const projection = view->getProjectionMatrixPtr()->m;
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column)
        {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += world[row * 4 + k] * projection[k * 4 + column];
            s.transform[row * 4 + column] = sum;
        }
}

// PE 0x1008C7D0, slot +0x10, with the batch drawn from the drawer's array through the 2D helper. The
// checks, the profiler scope, the state upload and the cursor's advance are the shipped body's.
void QuadDrawer::flush()
{
    if (m_suspended || !m_enabled)
    {
        m_vertexCount = 0;
        return;
    }
    if (m_captureMode)
        ::renddx9abi::Debug(DebugTypeError, kQuadDrawerFile, 521, "")
            << "try to flush between begin/end capture";

    static dx9rend::QueueProfiler profiler(std::string("QuadDrawer"));
    profiler.begin();

    const unsigned int count = m_vertexCount;
    if (!count || count >= 0x6000)
    {
        if (count > 0x6000)
        {
            ::renddx9abi::Debug(DebugTypeInfo, kQuadDrawerFile, 562, "")
                << count << " > " << 0x6000
                << " Dynamic VertexBuffer overrun detected, setting vertexCount to zero...";
            m_vertexCount = 0;
        }
        dx9rend::QueueProfiler::end();
        return;
    }

    if (count + m_basePos >= 0x6000)
        m_basePos = 0;

    uploadStateParams();
    quadvk::draw(m_vertices, count / 3u * 3u);

    m_basePos += count;
    m_vertexCount = 0;
    dx9rend::QueueProfiler::end();
}
