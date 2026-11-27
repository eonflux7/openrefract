// rend-rewrite M1.6: the Vulkan draw half of FontRenderer. Included by
// Code/BF2/GeomMisc/FontSystem/SwiffFont.cpp after the FontRenderer class in place of
// GeomMisc/FontSystem/FontRendererDraw.inc, so it sees the class and the unit's private helpers.
// Not a translation unit of its own.
//
// flush and drawSelection keep the shipped bodies - the technique and texture they set, the
// unlock, the stream and declaration bindings, the effect's Begin and pass - and record the pass
// through the 2D helper (Code/RendVk/Draw2D/Draw2D.h) instead of DrawPrimitive. The vertices are
// read back from the vertex buffer the draw would have used: a run can reuse vertices written in an
// earlier frame (SwiffFontObject::drawRun), so the current lock alone does not hold them. The
// technique and its parameters (transform, colour) are read back from the effect, the values the
// Font.fx techniques would read; the texture is the page the renderer holds (m_texture), on the GPU
// through texture::of (M2.5): a file-loaded page has no D3D9 texture to read back. Regular,
// RegularScaled and SelectionQuad draw; any other technique is logged once and skipped.

namespace fontvk {

static_assert(sizeof(FontVertex) == sizeof(::rendvk::draw2d::Vertex) &&
                  offsetof(FontVertex, color) == offsetof(::rendvk::draw2d::Vertex, colour) &&
                  offsetof(FontVertex, u) == offsetof(::rendvk::draw2d::Vertex, u),
              "the FONT_VBS vertex is the helper's vertex");

ID3DXEffect* effectOf(void* effect)
{
    return static_cast<ID3DXEffect*>(dx9rend::effectD3dxHandle(effect));
}

// The current technique's name; empty without one.
std::string techniqueName(ID3DXEffect* fx)
{
    D3DXHANDLE technique = fx ? fx->GetCurrentTechnique() : nullptr;
    D3DXTECHNIQUE_DESC desc;
    if (!technique || FAILED(fx->GetTechniqueDesc(technique, &desc)) || !desc.Name)
        return std::string();
    return desc.Name;
}

// The parameter's value as the effect holds it (`bytes` of floats).
void value(ID3DXEffect* fx, void* param, float* out, unsigned int bytes)
{
    ::memset(out, 0, bytes);
    fx->GetValue(::renddx9abi::d3dxHandle(paramGetHandle(param)), out, bytes);
}

void logSkipped(const std::string& technique)
{
    static std::set<std::string> logged;
    if (!logged.insert(technique).second)
        return;
    std::fprintf(stderr, "[rend-vk] FontRenderer: technique '%s' is not drawn yet (logged once)\n",
                 technique.c_str());
    std::fflush(stderr);
}

// Records pass 0 of the current technique over `count` vertices of the 24-byte FONT_VBS buffer
// `vb` from `first` (Regular, RegularScaled, sampling `page`, an EngineTexture), or over the
// 12-byte positions of the FONTSELECTION buffer (SelectionQuad, `count` 4 from 0).
void drawPass(void* effect, void* paramTransform, void* paramDiffuse, const void* page, void* vb,
              unsigned int first, unsigned int count)
{
    using namespace ::rendvk;
    ID3DXEffect* fx = effectOf(effect);
    if (!fx || !count)
        return;
    const std::string technique = techniqueName(fx);
    draw2d::Draw d;
    d.vertexCount = count;
    float transform[16];
    static std::vector<draw2d::Vertex> positions;
    const void* mapped = nullptr;
    if (technique == "Regular" || technique == "RegularScaled")
    {
        // VSRegular: positions as they are, the vertex colour; PSRegular(Scaled): the texture
        // times the colour, clamped, point (Regular) or linear (RegularScaled), no mips.
        d.topology = gfx::Topology::triangleList;
        d.flags = draw2d::kVertexColour | draw2d::kTexture;
        d.gpuTexture = texture::of(static_cast<const dx9rend::EngineTexture*>(page));
        const gfx::Filter filter = technique == "Regular" ? gfx::Filter::nearest : gfx::Filter::linear;
        d.sampler.magFilter = d.sampler.minFilter = filter;
        d.sampler.mipFilter = gfx::MipFilter::none;
        d.sampler.addressU = d.sampler.addressV = gfx::AddressMode::clamp;
        mapped = dx9rend::vertexBufferLock(vb, first, count, 0x10 /* D3DLOCK_READONLY */);
        d.vertices = static_cast<const draw2d::Vertex*>(mapped);
    }
    else if (technique == "SelectionQuad")
    {
        // VSSelectionQuad: the position through WorldView, DiffuseColor; no pixel shader, the
        // fixed-function stage selects the diffuse colour.
        d.topology = gfx::Topology::triangleStrip;
        d.flags = 0;
        value(fx, paramTransform, transform, sizeof(transform));
        d.transform = transform;
        value(fx, paramDiffuse, d.colour, sizeof(d.colour));
        mapped = dx9rend::vertexBufferLock(vb, first, count, 0x10 /* D3DLOCK_READONLY */);
        if (mapped)
        {
            const float* p = static_cast<const float*>(mapped);
            positions.resize(count);
            for (unsigned int i = 0; i < count; ++i)
            {
                draw2d::Vertex& out = positions[i];
                out.x = p[3 * i];
                out.y = p[3 * i + 1];
                out.z = p[3 * i + 2];
                out.colour = 0;
                out.u = out.v = 0.0f;
            }
            d.vertices = positions.data();
        }
    }
    else
    {
        logSkipped(technique);
        return;
    }
    // As the renderer's draw wrappers do before the device draw: issue the state manager's deferred
    // states (render states, targets, the effect's parameter changes) so the helper sees them.
    dx9rend::stateManagerPreDrawApply();
    if (d.vertices)
        draw2d::draw(d);
    if (mapped)
        dx9rend::vertexBufferUnlock(vb);
}

} // namespace fontvk

// PE 0x100A19C0, with the draw through the 2D helper.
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
    fontvk::drawPass(m_effect, m_paramTransform, m_paramDiffuse, nullptr, m_selVb, 0, 4);
    effectEnd(m_effect);
}

// PE 0x100A15A0, with the draw through the 2D helper.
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
    // DrawPrimitive's m_count / 3 triangles: whole triangles only.
    fontvk::drawPass(m_effect, m_paramTransform, m_paramDiffuse, m_texture, m_vb[m_vbIndex],
                     m_start, m_count / 3 * 3);
    effectEnd(m_effect);
    m_count = 0;
    m_start = m_cursor;
}
