// rend-rewrite M1.5: the Vulkan draw half of SwiffRender. Included by Code/BF2/Geom/SwiffRender.cpp
// inside its anonymous namespace in place of Geom/SwiffRenderDraw.inc, so it sees the renderer's
// own types. Not a translation unit of its own.
//
// Since M6.15 the half keeps its own state and sets no D3D9 state (decision 10). What the shipped
// bodies gave the effect - the technique, the transform, the diffuse colour, the texture generation
// rows and the texture - is kept in swiffvk::g_state by the same bodies (applyStyleState, the display
// seams); the effect's Begin and passes, the state manager and the device are not called. The
// vertex ring is three CPU arrays of the shipped size in place of the buffer manager's buffers, never
// locked (`locked` stays 0, so the shared bodies' unlocks do not run). The display's viewport, the
// credits scissor and the clip masks set the 2D helper's clip (Code/RendVk/Draw2D/Draw2D.h), which
// the font renderer's draws keep. Shape, ShapeTextureWrap, ShapeTextureClamp and Line draw; the
// TS0-TS3 techniques are logged once each and skipped, as before.

namespace swiffvk {

// The ring's size in vertices of x, y, z and a D3DCOLOR, as the shipped SWIFF_VBS buffers.
const unsigned int kRingVertices = 10002;

// What the effect held: SwiffMenu.fx's parameters and the technique, by its techRecord index.
struct State
{
    unsigned int technique = 0;  // 5 Shape, 6 ShapeTextureWrap, 7 ShapeTextureClamp, 8 Line, 1-4 TS0-TS3
    float transform[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float diffuse[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float texGenS[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float texGenT[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ::rendvk::gfx::Texture texture;  // a registry record's texture, or a movie's frame
};
State g_state;

// The stencil masks and colour writes at each open display's start, put back at its end, as the
// state manager's push and pop bracketed the display's render states.
std::vector<::rendvk::draw2d::Masking> g_saved;

const char* techniqueName(unsigned int index)
{
    static const char* const names[9] = {"(none)", "TS0", "TS1", "TS2", "TS3", "Shape",
                                         "ShapeTextureWrap", "ShapeTextureClamp", "Line"};
    return index < 9 ? names[index] : "(unknown)";
}

// effectSetTechniqueRecord(s->effect, s->techRecord[index]), kept.
void setTechnique(unsigned int index)
{
    g_state.technique = index;
}

void logSkipped(unsigned int technique)
{
    static std::set<unsigned int> logged;
    if (!logged.insert(technique).second)
        return;
    std::fprintf(stderr, "[rend-vk] SwiffRender: technique '%s' is not drawn yet (logged once)\n",
                 techniqueName(technique));
    std::fflush(stderr);
}

// Records the current technique over `count` vertices.
void draw(::rendvk::gfx::Topology topology, const ::rendvk::draw2d::Vertex* vertices, unsigned int count)
{
    using namespace ::rendvk;
    if (!count)
        return;
    draw2d::Draw d;
    d.name = "swiff";
    d.topology = topology;
    d.vertices = vertices;
    d.vertexCount = count;
    // Swiff's display state block (sr_beginDisplay): alpha blending, no culling, no depth, no alpha
    // test; the textured fills set the same blending again (applyStyleState).
    d.blend = draw2d::alphaBlend();
    const State& st = g_state;
    switch (st.technique)
    {
    case 5:
        // VSShape: positions as they are, the vertex colour.
        d.flags = draw2d::kVertexColour;
        break;
    case 8:
        // VSLine: positions as they are, DiffuseColor.
        d.flags = 0;
        std::memcpy(d.colour, st.diffuse, sizeof(d.colour));
        break;
    case 6:
    case 7:
        // VSShapeTexture and PSRegularWrap/Clamp: WorldView, DiffuseColor, TexGenS/T from the
        // untransformed position, the position's z as the selector; linear filtering, no mips.
        d.flags = draw2d::kTexture | draw2d::kTexGen | draw2d::kSelector;
        d.transform = st.transform;
        std::memcpy(d.colour, st.diffuse, sizeof(d.colour));
        std::memcpy(d.texGenS, st.texGenS, sizeof(d.texGenS));
        std::memcpy(d.texGenT, st.texGenT, sizeof(d.texGenT));
        d.gpuTexture = st.texture;
        d.sampler.mipFilter = gfx::MipFilter::none;
        d.sampler.addressU = d.sampler.addressV =
            st.technique == 6 ? gfx::AddressMode::wrap : gfx::AddressMode::clamp;
        break;
    default:
        logSkipped(st.technique);
        return;
    }
    draw2d::draw(d);
}

} // namespace swiffvk

// PE 0x10153140, with the ring in CPU memory: next of three, cursor 0, never locked.
float* ringAdvance(SwiffRender* s)
{
    if (++s->vbIndex >= 3)
        s->vbIndex = 0;
    s->vbCursor = 0;
    ::rendvk::draw2d::CpuBuffer* ring = static_cast<::rendvk::draw2d::CpuBuffer*>(s->vb[s->vbIndex]);
    float* base = ring ? static_cast<float*>(ring->at(0)) : 0;
    s->vbBase = base;
    return base;
}

// The ring's three buffers (sr_initialize's SWIFF_VBS loop): 10002 vertices of 16 bytes.
void ringCreate(SwiffRender* s)
{
    for (int i = 0; i < 3; ++i)
        s->vb[i] = new ::rendvk::draw2d::CpuBuffer(swiffvk::kRingVertices, 16);
    s->vbBase = 0;
}

// Their release (sr_teardown).
void ringRelease(SwiffRender* s)
{
    for (int i = 0; i < 3; ++i)
    {
        delete static_cast<::rendvk::draw2d::CpuBuffer*>(s->vb[i]);
        s->vb[i] = 0;
    }
}

// PE 0x10153D00, keeping what it gives the effect (the technique, the diffuse colour, the texture
// generation rows, the texture) in swiffvk::g_state. The blending it sets is every Swiff draw's.
void applyStyleState(SwiffRender* s, SwiffStyle* style)
{
    using namespace ::dice::hfe::dx9rend;

    switch (style->mode)
    {
    case 1: swiffvk::setTechnique(5); break;   // "Shape"
    case 2: swiffvk::setTechnique(6); break;   // "ShapeTextureWrap"
    case 3: swiffvk::setTechnique(7); break;   // "ShapeTextureClamp"
    default: break;
    }

    if (style->mode == 1)
    {
        // Solid: latch the diffuse floats, unbind the texture.
        s->currentTexture = 0;
        float diffuse[4];
        diffuse[0] = (float)style->rgba[0] * 0.0039215689f;
        diffuse[1] = (float)style->rgba[1] * 0.0039215689f;
        diffuse[2] = (float)style->rgba[2] * 0.0039215689f;
        diffuse[3] = (float)style->rgba[3] * 0.0039215689f;
        s->solidColor[0] = diffuse[0];
        s->solidColor[1] = diffuse[1];
        s->solidColor[2] = diffuse[2];
        s->solidColor[3] = diffuse[3];
        swiffvk::g_state.texture = ::rendvk::gfx::Texture();
        return;
    }

    if (style->mode == 2 || style->mode == 3)
    {
        // Textured: the cxform-derived diffuse, the texgen rows, the texture.
        const bool additive = style->hasAdditive != 0;
        float* diffuse = swiffvk::g_state.diffuse;
        if (additive)
        {
            diffuse[0] = style->cxform[1] * 0.0039215689f;   // the ADD components / 255
            diffuse[1] = style->cxform[3] * 0.0039215689f;
            diffuse[2] = style->cxform[5] * 0.0039215689f;
            diffuse[3] = 1.0f;
        }
        else
        {
            diffuse[0] = style->cxform[0];                   // the MUL components, raw
            diffuse[1] = style->cxform[2];
            diffuse[2] = style->cxform[4];
            diffuse[3] = style->cxform[6];
        }

#if !defined(_MSC_VER)
        // [CHOSEN, not recovered] FILD reads signed dimensions; reciprocals
        // remain in x87 registers until each texgen product is stored.
        const bf2x87::Real invW = bf2x87::div(bf2x87::wide(1), bf2x87::wide(style->texW));
        const bf2x87::Real invH = bf2x87::div(bf2x87::wide(1), bf2x87::wide(style->texH));
#else
        const double invW = 1.0 / style->texW;
        const double invH = 1.0 / style->texH;
#endif
        float* texGenS = swiffvk::g_state.texGenS;
        float* texGenT = swiffvk::g_state.texGenT;
        texGenS[0] = static_cast<float>(invW * style->texMatrix[0]);
        texGenS[1] = static_cast<float>(invW * style->texMatrix[1]);
        texGenS[2] = 0.0f;
        texGenS[3] = static_cast<float>(invW * style->texMatrix[2]);
        texGenT[0] = static_cast<float>(invH * style->texMatrix[3]);
        texGenT[1] = static_cast<float>(invH * style->texMatrix[4]);
        texGenT[2] = 0.0f;
        texGenT[3] = static_cast<float>(invH * style->texMatrix[5]);

        if (style->texId != -1)
        {
            SwiffTextureRecord* rec = s->registry.byId(style->texId);

            // The per-texture technique override map: name -> index into techRecord[].
            const std::map<std::string, int>::const_iterator node =
                s->texTechniqueMap.find(rec->name);
            if (node != s->texTechniqueMap.end())
                swiffvk::setTechnique(static_cast<unsigned int>(node->second));

            // The latch keeps what the D3D9 body binds: the record's texture, or the frame target
            // in place of its D3D9 texture.
            void* d3dTexture = 0;
            ::rendvk::gfx::Texture gpu;
            if (rec)
            {
                if (rec->video)
                {
                    // The movie-fill arm: advance the Bink movie one frame (BinkWait-gated,
                    // so it only decodes when the clock says it is time) and bind the VideoTarget's
                    // texture, which the frame was copied into.
                    void* frame = videoAcquireFrame(rec->video);
                    d3dTexture = frame;
                    gpu = videoTargetGpuTexture(frame);
                    videoDoFrame(rec->video);
                    static_cast<IBase*>(frame)->release();
                }
                else
                {
                    d3dTexture = rec->texture;
                    gpu = swiffImageTexture(rec->texture);
                }
            }
            swiffvk::g_state.texture = gpu;
            s->currentTexture = d3dTexture;
        }
    }
}

// PE 0x10154220, with the draw through the 2D helper.
void flushStrip(SwiffRender* s)
{
    if (!s->vbCursor)
        return;

    applyStyleState(s, &s->style[3]);          // the flush latch at +380

    // The strip in the ring: x, y, z (the selector of textured fills) and a D3DCOLOR, from the
    // start of the buffer.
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

    // Every technique drawn has one pass.
    swiffvk::draw(::rendvk::gfx::Topology::triangleStrip, vertices.data(), count);
    ++s->stats[1];                             // +1064

    ringAdvance(s);
    s->style[3].mode = 0;                      // the latch is consumed
}

// PE 0x101546D0, with the draw through the 2D helper.
void RD9_THUNK sr_drawLineStrip(void* self RD9_THUNK_EDX, const short* verts, unsigned int count)
{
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
    swiffvk::setTechnique(8);                                // "Line"

    float* diffuse = swiffvk::g_state.diffuse;
    diffuse[0] = (float)s->style[2].rgba[0] * 0.0039215689f;
    diffuse[1] = (float)s->style[2].rgba[1] * 0.0039215689f;
    diffuse[2] = (float)s->style[2].rgba[2] * 0.0039215689f;
    diffuse[3] = (float)s->style[2].rgba[3] * 0.0039215689f;

    // As in Geom/SwiffRenderDraw.inc, bounded to the ring convention (docs/retail-fixes.md).
    static ::rendvk::draw2d::Vertex scratch[0x2712];
    if (count > 0x2712)
        count = 0x2712;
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

    swiffvk::draw(::rendvk::gfx::Topology::lineStrip, scratch, count);
    ++s->stats[4];              // +1076
}

// ------------------------------------------------------------------------------- the display

// sr_beginDisplay's opening: the state manager's push (the stencil masks and colour writes are
// saved) and the viewport the display draws into, saved for sr_endDisplay.
void displayBegin(D3DVIEWPORT9& output)
{
    swiffvk::g_saved.push_back(::rendvk::draw2d::masking());
    int32_t x, y;
    uint32_t width, height;
    ::rendvk::draw2d::viewport(x, y, width, height);
    output.X = static_cast<DWORD>(x);
    output.Y = static_cast<DWORD>(y);
    output.Width = width;
    output.Height = height;
    output.MinZ = 0.0f;
    output.MaxZ = 1.0f;
}

// The state manager's pop: the stencil masks and colour writes as the display found them.
void displayPop()
{
    if (swiffvk::g_saved.empty())
        return;
    ::rendvk::draw2d::setMasking(swiffvk::g_saved.back());
    swiffvk::g_saved.pop_back();
}

// The margins beside the menu's area, cleared to black (D3D9's Clear of the target only).
void displayClear(const D3DRECT* rects, unsigned int count)
{
    ::rendvk::gfx::Rect r[2];
    for (unsigned int i = 0; i < count && i < 2; ++i)
        r[i] = ::rendvk::gfx::Rect{rects[i].x1, rects[i].y1, static_cast<uint32_t>(rects[i].x2 - rects[i].x1),
                                   static_cast<uint32_t>(rects[i].y2 - rects[i].y1)};
    ::rendvk::draw2d::clear(r, count < 2 ? count : 2, ::rendvk::gfx::Colour{0.0f, 0.0f, 0.0f, 1.0f});
}

void displaySetViewport(const D3DVIEWPORT9& vp)
{
    ::rendvk::draw2d::setViewport(static_cast<int32_t>(vp.X), static_cast<int32_t>(vp.Y), vp.Width, vp.Height);
}

// The transform parameter (sr_beginDisplay and sr_setTransform).
void displayTransform(SwiffRender*, const float* combined)
{
    std::memcpy(swiffvk::g_state.transform, combined, sizeof(swiffvk::g_state.transform));
}

// The display's eleven render states. Blending on, no culling, no depth and no alpha test are
// every Swiff draw's own (swiffvk::draw); the stencil test goes off, the reference and the colour
// writes stay.
void displayStates()
{
    ::rendvk::draw2d::setStencil(::rendvk::draw2d::Stencil::off, ::rendvk::draw2d::masking().ref);
}

// The credits' scissor, or none.
void displayScissor(const RECT* rect)
{
    if (!rect)
    {
        ::rendvk::draw2d::setScissor(nullptr);
        return;
    }
    const ::rendvk::gfx::Rect r{rect->left, rect->top,
                                static_cast<uint32_t>(rect->right > rect->left ? rect->right - rect->left : 0),
                                static_cast<uint32_t>(rect->bottom > rect->top ? rect->bottom - rect->top : 0)};
    ::rendvk::draw2d::setScissor(&r);
}

// sr_endDisplay's closing after its flushes: the viewport restored, the texture unbound and the
// state manager's pop.
void displayEnd(SwiffRender* s)
{
    displaySetViewport(*reinterpret_cast<const D3DVIEWPORT9*>(s->savedViewport));
    if (s->effect)
        swiffvk::g_state.texture = ::rendvk::gfx::Texture();
    displayPop();
}

// ------------------------------------------------------------------------------- the masks

// PE 0x10154320. Begin the Flash clip-mask trio over the stencil buffer.
void RD9_THUNK sr_beginMask(void* self RD9_THUNK_EDX)
{
    SwiffRender* s = static_cast<SwiffRender*>(self);
    if (sstEnabled()) { ++g_sst.nMasks; SST("[swiff]   beginMask (ref %u)", s->stencilRef); }   // [TEMP] tracer
    if (!s->swiffHost || hostSuppressed(s))
        return;
    flushStrip(s);
    fontRendererFlush(s->fontRenderer);             // 0x1015434E
    ++s->stats[2];      // +1068
    if (++s->stencilRef == 0)      // the shipped 0xFF wrap: 255 rolls to 1
        s->stencilRef = 1;
    // Stencil always, replace with the reference, both masks 0xFF, no colour: the mask is stencil-only.
    ::rendvk::draw2d::setStencil(::rendvk::draw2d::Stencil::writeMask, s->stencilRef);
    ::rendvk::draw2d::setColourWrites(false);
}

// PE 0x10154400
void RD9_THUNK sr_endMask(void* self RD9_THUNK_EDX)
{
    SwiffRender* s = static_cast<SwiffRender*>(self);
    SST("[swiff]   endMask (ref %u)", s->stencilRef);   // [TEMP] tracer
    if (!s->swiffHost || hostSuppressed(s))
        return;
    flushStrip(s);
    fontRendererFlush(s->fontRenderer);             // 0x1015442A
    ++s->stats[2];
    // Colour on, stencil equal to the reference, keep: draw inside the mask.
    ::rendvk::draw2d::setColourWrites(true);
    ::rendvk::draw2d::setStencil(::rendvk::draw2d::Stencil::insideMask, s->stencilRef);
}

// PE 0x101544A0
void RD9_THUNK sr_disableMask(void* self RD9_THUNK_EDX)
{
    SwiffRender* s = static_cast<SwiffRender*>(self);
    SST("[swiff]   disableMask");   // [TEMP] tracer
    if (!s->swiffHost || hostSuppressed(s))
        return;
    flushStrip(s);
    fontRendererFlush(s->fontRenderer);             // 0x101544C6
    ++s->stats[2];
    // The stencil test off; the reference and the colour writes stay.
    ::rendvk::draw2d::setStencil(::rendvk::draw2d::Stencil::off, ::rendvk::draw2d::masking().ref);
}
