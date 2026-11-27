// rend-rewrite M1.5: the Vulkan draw half of SwiffRender. Included by Code/BF2/Geom/SwiffRender.cpp
// inside its anonymous namespace in place of Geom/SwiffRenderDraw.inc, so it sees the renderer's
// own types. Not a translation unit of its own.
//
// flushStrip and sr_drawLineStrip keep the shipped bodies - the style latch, the vertex ring, the
// effect's Begin and passes, the statistics - and record each pass through the 2D helper
// (Code/RendVk/Draw2D/Draw2D.h) instead of DrawPrimitive. The passes still set their render states
// through the state manager, which issues them before each draw as the renderer's draw wrappers
// do, and the helper draws with them (the wrappers' frame statistics are not counted); the
// technique and its parameters
// (transform, colour, texture generation, texture) are read back from the effect, the values the
// SwiffMenu.fx techniques would read. Shape, ShapeTextureWrap, ShapeTextureClamp and Line draw;
// TS0-TS3 and any other technique are logged once each and skipped.

namespace swiffvk {

// The effect's D3DX interface.
ID3DXEffect* effectOf(SwiffRender* s)
{
    return static_cast<ID3DXEffect*>(::dice::hfe::dx9rend::effectD3dxHandle(s->effect));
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
    std::memset(out, 0, bytes);
    fx->GetValue(::renddx9abi::d3dxHandle(paramGetHandle(param)), out, bytes);
}

void logSkipped(const std::string& technique, unsigned int pass)
{
    static std::set<std::string> logged;
    const std::string key = technique + "/" + std::to_string(pass);
    if (!logged.insert(key).second)
        return;
    std::fprintf(stderr, "[rend-vk] SwiffRender: technique '%s' pass %u is not drawn yet (logged once)\n",
                 technique.c_str(), pass);
    std::fflush(stderr);
}

// Records pass `pass` of the current technique over `count` vertices.
void drawPass(SwiffRender* s, unsigned int pass, ::rendvk::gfx::Topology topology,
              const ::rendvk::draw2d::Vertex* vertices, unsigned int count)
{
    using namespace ::rendvk;
    ID3DXEffect* fx = effectOf(s);
    if (!fx || !count)
        return;
    const std::string technique = techniqueName(fx);
    draw2d::Draw d;
    d.topology = topology;
    d.vertices = vertices;
    d.vertexCount = count;
    float transform[16];
    IDirect3DBaseTexture9* texture = nullptr;
    if (technique == "Shape" && pass == 0)
    {
        // VSShape: positions as they are, the vertex colour.
        d.flags = draw2d::kVertexColour;
    }
    else if (technique == "Line" && pass == 0)
    {
        // VSLine: positions as they are, DiffuseColor.
        d.flags = 0;
        value(fx, s->paramDiffuse, d.colour, sizeof(d.colour));
    }
    else if ((technique == "ShapeTextureWrap" || technique == "ShapeTextureClamp") && pass == 0)
    {
        // VSShapeTexture and PSRegularWrap/Clamp: WorldView, DiffuseColor, TexGenS/T from the
        // untransformed position, the position's z as the selector; linear filtering, no mips.
        d.flags = draw2d::kTexture | draw2d::kTexGen | draw2d::kSelector;
        value(fx, s->paramTransform, transform, sizeof(transform));
        d.transform = transform;
        value(fx, s->paramDiffuse, d.colour, sizeof(d.colour));
        value(fx, s->paramTexGenS, d.texGenS, sizeof(d.texGenS));
        value(fx, s->paramTexGenT, d.texGenT, sizeof(d.texGenT));
        fx->GetTexture(::renddx9abi::d3dxHandle(paramGetHandle(s->paramTexture)), &texture);
        d.texture = texture;
        d.sampler.mipFilter = gfx::MipFilter::none;
        const gfx::AddressMode address =
            technique == "ShapeTextureWrap" ? gfx::AddressMode::wrap : gfx::AddressMode::clamp;
        d.sampler.addressU = d.sampler.addressV = address;
    }
    else
    {
        logSkipped(technique, pass);
        return;
    }
    // As the renderer's draw wrappers do before the device draw: issue the state manager's deferred
    // states (render states, targets, the effect's parameter changes) so the helper sees them.
    ::dice::hfe::dx9rend::stateManagerPreDrawApply();
    draw2d::draw(d);
    if (texture)
        texture->Release();
}

} // namespace swiffvk

// PE 0x10154220, with the draw through the 2D helper.
void flushStrip(SwiffRender* s)
{
    using namespace ::dice::hfe::dx9rend;
    if (!s->vbCursor)
        return;

    applyStyleState(s, &s->style[3]);          // the flush latch at +380

    // The strip in the ring buffer: x, y, z (the selector of textured fills) and a D3DCOLOR, from
    // the start of the buffer.
    static std::vector<::rendvk::draw2d::Vertex> vertices;
    const unsigned int count = s->vbBase ? s->vbCursor : 0;
    vertices.resize(count);
    for (unsigned int i = 0; i < count; ++i)
    {
        const float* v = s->vbBase + 4 * i;
        ::rendvk::draw2d::Vertex& out = vertices[i];
        out.x = v[0];
        out.y = v[1];
        out.z = v[2];
        std::memcpy(&out.colour, v + 3, sizeof(out.colour));
        out.u = out.v = 0.0f;
    }

    if (s->locked)
    {
        vertexBufferUnlock(s->vb[s->vbIndex]);
        s->locked = 0;
    }
    vertexBufferBindStream(s->vb[s->vbIndex], 0);
    vertexDeclarationBind(s->decl);

    const unsigned int passes = effectBegin(s->effect);

    for (unsigned int i = 0; i < passes; ++i)
    {
        effectBeginPass(s->effect, i);
        swiffvk::drawPass(s, i, ::rendvk::gfx::Topology::triangleStrip, vertices.data(), count);
        ++s->stats[1];                         // +1064
    }
    effectEnd(s->effect);

    ringAdvance(s);
    s->style[3].mode = 0;                      // the latch is consumed
}

// PE 0x101546D0, with the draw through the 2D helper.
void RD9_THUNK sr_drawLineStrip(void* self RD9_THUNK_EDX, const short* verts, unsigned int count)
{
    using namespace ::dice::hfe::dx9rend;
    SwiffRender* s = static_cast<SwiffRender*>(self);
    if (sstEnabled())   // [TEMP] tracer
    {
        ++g_sst.nLines;
        const int n = (int)count;
        const SwiffStyle* l = &s->style[2];
        SST("[swiff]   drawLineStrip n=%u mode=%d rgba=%02X%02X%02X%02X width=%.2f v0=(%d,%d) vN=(%d,%d) "
            "suppressed=%d",
            count, l->mode, l->rgba[0], l->rgba[1], l->rgba[2], l->rgba[3], l->width,
            n > 0 ? verts[0] : 0, n > 0 ? verts[1] : 0,
            n > 0 ? verts[2 * n - 2] : 0, n > 0 ? verts[2 * n - 1] : 0,
            (int)(!s->swiffHost || hostSuppressed(s)));
    }
    if (!s->swiffHost || hostSuppressed(s))
        return;

    flushStrip(s);
    applyStyleState(s, &s->style[2]);                        // the line style at +296
    effectSetTechniqueRecord(s->effect, s->techRecord[8]);   // "Line"
    vertexDeclarationBind(s->decl);

    float diffuse[4];
    diffuse[0] = (float)s->style[2].rgba[0] * 0.0039215689f;
    diffuse[1] = (float)s->style[2].rgba[1] * 0.0039215689f;
    diffuse[2] = (float)s->style[2].rgba[2] * 0.0039215689f;
    diffuse[3] = (float)s->style[2].rgba[3] * 0.0039215689f;
    paramSetValue(s->paramDiffuse, diffuse, 0);

    // As in Geom/SwiffRenderDraw.inc, bounded to the ring convention (docs/retail-fixes.md).
    static ::rendvk::draw2d::Vertex scratch[0x2712];
    if (count > 0x2712)
        count = 0x2712;
    const unsigned int passes = effectBegin(s->effect);
    for (unsigned int i = 0; i < count; ++i)
    {
        const double x = (double)verts[2 * i]     - 0.5;
        const double y = (double)verts[2 * i + 1] - 0.5;
        scratch[i].x = transformCoordinate(x, y, s->mtxCurrent, 0);
        scratch[i].y = transformCoordinate(x, y, s->mtxCurrent, 1);
        scratch[i].z = 0.0f;
        scratch[i].colour = 0;
        scratch[i].u = scratch[i].v = 0.0f;
    }

    for (unsigned int i = 0; i < passes; ++i)
    {
        effectBeginPass(s->effect, i);
        swiffvk::drawPass(s, i, ::rendvk::gfx::Topology::lineStrip, scratch, count);
        ++s->stats[4];              // +1076
    }
    effectEnd(s->effect);
}
