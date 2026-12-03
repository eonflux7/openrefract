// The Swiff draw calls and the bodies that set D3D9 state, moved out of SwiffRender.cpp unchanged and
// included by it inside its anonymous namespace, so that the rend-rewrite Vulkan build can include
// its own draw half (Code/RendVk/Swiff/SwiffRenderDraw.inc) in their place. The display seams hold
// the device and state-manager statements of sr_beginDisplay, sr_setTransform, sr_endDisplay, the
// initialisation and the teardown, in their shipped order. Not a translation unit of its own.

// PE 0x10153140 - advance the VB ring: unlock, next of three, cursor 0, lock discard.
float* ringAdvance(SwiffRender* s)
{
    using namespace ::dice::hfe::dx9rend;
    if (s->locked)
    {
        vertexBufferUnlock(s->vb[s->vbIndex]);
        s->locked = 0;
    }
    if (++s->vbIndex >= 3)
        s->vbIndex = 0;
    s->vbCursor = 0;
    float* base = static_cast<float*>(vertexBufferLock(s->vb[s->vbIndex], 0, 0, 0x2000));
    s->vbBase = base;
    if (base)
        s->locked = 1;
    return base;
}

// PE 0x10153D00 - bind the technique, diffuse/texgen parameters, and texture for one style block.
void applyStyleState(SwiffRender* s, SwiffStyle* style)
{
    using namespace ::dice::hfe::dx9rend;

    switch (style->mode)
    {
    case 1: effectSetTechniqueRecord(s->effect, s->techRecord[5]); break;   // "Shape"
    case 2: effectSetTechniqueRecord(s->effect, s->techRecord[6]); break;   // "ShapeTextureWrap"
    case 3: effectSetTechniqueRecord(s->effect, s->techRecord[7]); break;   // "ShapeTextureClamp"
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
        void* fx = effectD3dxHandle(s->effect);
        void* handle = paramGetHandle(s->paramTexture);
        fxSetTexture(fx, handle, 0);
        return;
    }

    if (style->mode == 2 || style->mode == 3)
    {
        // Textured: alpha-blend states, the cxform-derived diffuse, the texgen rows, the texture.
        const bool additive = style->hasAdditive != 0;
        smSetRenderState(27, 1);     // D3DRS_ALPHABLENDENABLE
        smSetRenderState(19, 5);     // D3DRS_SRCBLEND  = srcalpha
        smSetRenderState(20, 6);     // D3DRS_DESTBLEND = invsrcalpha

        float diffuse[4];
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
        paramSetValue(s->paramDiffuse, diffuse, 0);

#if !defined(_MSC_VER)
        // [CHOSEN, not recovered] FILD reads signed dimensions; reciprocals
        // remain in x87 registers until each texgen product is stored.
        const bf2x87::Real invW = bf2x87::div(bf2x87::wide(1), bf2x87::wide(style->texW));
        const bf2x87::Real invH = bf2x87::div(bf2x87::wide(1), bf2x87::wide(style->texH));
#else
        const double invW = 1.0 / style->texW;
        const double invH = 1.0 / style->texH;
#endif
        float texGenS[4], texGenT[4];
        texGenS[0] = static_cast<float>(invW * style->texMatrix[0]);
        texGenS[1] = static_cast<float>(invW * style->texMatrix[1]);
        texGenS[2] = 0.0f;
        texGenS[3] = static_cast<float>(invW * style->texMatrix[2]);
        texGenT[0] = static_cast<float>(invH * style->texMatrix[3]);
        texGenT[1] = static_cast<float>(invH * style->texMatrix[4]);
        texGenT[2] = 0.0f;
        texGenT[3] = static_cast<float>(invH * style->texMatrix[5]);
        paramSetValue(s->paramTexGenS, texGenS, 0);
        paramSetValue(s->paramTexGenT, texGenT, 0);

        if (style->texId != -1)
        {
            SwiffTextureRecord* rec = s->registry.byId(style->texId);

            // The per-texture technique override map: name -> index into techRecord[].
            const std::map<std::string, int>::const_iterator node =
                s->texTechniqueMap.find(rec->name);
            if (node != s->texTechniqueMap.end())
            {
                const unsigned int idx = static_cast<unsigned int>(node->second);
                effectSetTechniqueRecord(s->effect, s->techRecord[idx]);
            }

            void* d3dTexture = 0;
            if (rec)
            {
                if (rec->video)
                {
                    // The movie-fill arm: advance the Bink movie one frame (BinkWait-gated,
                    // so it only decodes when the clock says it is time) and bind the VideoTarget's
                    // D3D texture, which the frame was copied into.
                    void* frame = videoAcquireFrame(rec->video);
                    d3dTexture = videoTargetD3DTexture(frame);
                    videoDoFrame(rec->video);
                    static_cast<IBase*>(frame)->release();
                }
                else
                {
                    d3dTexture = rec->texture;
                }
            }
            void* fx = effectD3dxHandle(s->effect);
            void* handle = paramGetHandle(s->paramTexture);
            fxSetTexture(fx, handle, d3dTexture);
            s->currentTexture = d3dTexture;
        }
    }
}


// sub_10154220 - flush the accumulated strip: apply the latched style, unlock, bind stream + decl,
// effect begin -> per-pass DrawPrimitive(trianglestrip, cursor-2), end, ring re-lock.

// PE 0x10154220
void flushStrip(SwiffRender* s)
{
    using namespace ::dice::hfe::dx9rend;
    if (!s->vbCursor)
        return;

    applyStyleState(s, &s->style[3]);          // the flush latch at +380

    if (s->locked)                             // PE 0x10154240: the unlock is conditional on the lock flag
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
        rendererDrawPrimitive(s->vbCursor - 2, 5 /* D3DPT_TRIANGLESTRIP */, 0);
        ++s->stats[1];                         // +1064
    }
    effectEnd(s->effect);

    ringAdvance(s);
    s->style[3].mode = 0;                      // the latch is consumed
}

// PE 0x101546D0. Line style + "Line" technique, transformed into the static
// scratch (unk_1025E9E0's role), drawn per pass with DrawPrimitiveUP(linestrip).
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

    // unk_1025E9E0's stand-in. [CHOSEN, not recovered] Retail fix "The Swiff line-strip draw is
    // bounded to its scratch array" (docs/retail-fixes.md): PE 0x101547B0 has no bounds check.
    // The shipped static's extent is unread; ours is sized to
    // the ring convention (10002 vertices) and the count is clamped to it rather than overrun.
    static float scratch[3 * 0x2712];
    if (count > 0x2712)
        count = 0x2712;
    const unsigned int passes = effectBegin(s->effect);
    float* v = scratch;
    for (unsigned int i = 0; i < count; ++i)
    {
        const double x = (double)verts[2 * i]     - 0.5;
        const double y = (double)verts[2 * i + 1] - 0.5;
        v[0] = transformCoordinate(x, y, s->mtxCurrent, 0);
        v[1] = transformCoordinate(x, y, s->mtxCurrent, 1);
        v[2] = 0.0f;
        v += 3;
    }

    for (unsigned int i = 0; i < passes; ++i)
    {
        effectBeginPass(s->effect, i);
        rendererDrawPrimitiveUP(count - 1, scratch, 12, 3 /* D3DPT_LINESTRIP */);
        ++s->stats[4];              // +1076
    }
    effectEnd(s->effect);
}

// ------------------------------------------------------------------------------- the seams

// The ring's three SWIFF_VBS buffers (sr_initialize).
void ringCreate(SwiffRender* s)
{
    using namespace ::dice::hfe::dx9rend;
    const int previousPool = bufferManagerSwapPool(0);
    for (int i = 0; i < 3; ++i)
        s->vb[i] = bufferManagerCreateVertexBuffer(10002, 16, 0x208, "SWIFF_VBS");
    s->vbBase = 0;
    bufferManagerSwapPool(previousPool);
}

// Their release (sr_teardown), after the guarded unlock.
void ringRelease(SwiffRender* s)
{
    using namespace ::dice::hfe::dx9rend;
    for (int i = 0; i < 3; ++i)
    {
        if (s->vb[i])
            vertexBufferRelease(s->vb[i]);
        s->vb[i] = 0;
    }
}

// sr_beginDisplay's opening: the state manager's push and the viewport saved into `output`.
void displayBegin(D3DVIEWPORT9& output)
{
    using namespace ::dice::hfe::dx9rend;
    IDirect3DDevice9* device = static_cast<IDirect3DDevice9*>(renderDevice());
    stateManagerPush();
    device->GetViewport(&output);
}

// The margins beside the menu's area, cleared to black.
void displayClear(const D3DRECT* margins, unsigned int count)
{
    using namespace ::dice::hfe::dx9rend;
    static_cast<IDirect3DDevice9*>(renderDevice())->Clear(count, margins, D3DCLEAR_TARGET, 0xff000000,
                                                         1.0f, 0);
}

void displaySetViewport(const D3DVIEWPORT9& vp)
{
    using namespace ::dice::hfe::dx9rend;
    static_cast<IDirect3DDevice9*>(renderDevice())->SetViewport(&vp);
}

// The transform parameter (sr_beginDisplay and sr_setTransform).
void displayTransform(SwiffRender* s, const float* combined)
{
    paramSetValue(s->paramTransform, combined, 0);
}

// The eleven state pairs, in the shipped order.
void displayStates()
{
    smSetRenderState(19, 5);     // srcblend  = srcalpha
    smSetRenderState(20, 6);     // destblend = invsrcalpha
    smSetRenderState(27, 1);     // alphablendenable
    smSetRenderState(22, 1);     // cullmode = none
    smSetRenderState(23, 8);     // zfunc = always
    smSetRenderState(7, 0);      // zenable off
    smSetRenderState(14, 0);     // zwriteenable off
    smSetRenderState(52, 0);     // stencilenable off
    smSetRenderState(15, 0);     // alphatestenable off
    smSetRenderState(9, 2);      // fillmode = solid
    smSetRenderState(28, 0);     // fogenable off
}

// The credits' scissor (D3DRS_SCISSORTESTENABLE, 174), or none.
void displayScissor(const RECT* rect)
{
    using namespace ::dice::hfe::dx9rend;
    IDirect3DDevice9* device = static_cast<IDirect3DDevice9*>(renderDevice());
    if (rect)
    {
        device->SetScissorRect(rect);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, 1);
    }
    else
    {
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, 0);
    }
}

// The state manager's pop.
void displayPop()
{
    ::dice::hfe::dx9rend::stateManagerPop();
}

// sr_endDisplay's closing after its flushes: the viewport restored, the texture unbound and
// committed, the state manager's pop.
void displayEnd(SwiffRender* s)
{
    using namespace ::dice::hfe::dx9rend;
    static_cast<IDirect3DDevice9*>(renderDevice())->SetViewport(reinterpret_cast<D3DVIEWPORT9*>(s->savedViewport));

    if (s->effect)
    {
        void* fx = effectD3dxHandle(s->effect);
        void* handle = paramGetHandle(s->paramTexture);
        fxSetTexture(fx, handle, 0);
        fxCommitChanges(effectD3dxHandle(s->effect));
    }
    stateManagerPop();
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
    smSetRenderState(52, 1);                 // stencilenable
    smSetRenderState(56, 8);                 // stencilfunc = always
    smSetRenderState(57, s->stencilRef);     // stencilref
    smSetRenderState(55, 3);                 // stencilpass = replace
    smSetRenderState(53, 1);                 // stencilfail = keep
    smSetRenderState(54, 1);                 // stencilzfail = keep
    smSetRenderState(59, 0xFFFFFFFF);        // stencilwritemask
    smSetRenderState(58, 0xFFFFFFFF);        // stencilmask
    smSetRenderState(168, 0);                // colorwriteenable off - the mask is stencil-only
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
    smSetRenderState(168, 15);               // colorwriteenable on
    smSetRenderState(57, s->stencilRef);
    smSetRenderState(56, 3);                 // stencilfunc = equal - draw inside the mask
    smSetRenderState(55, 1);                 // keep
    smSetRenderState(53, 1);
    smSetRenderState(54, 1);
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
    smSetRenderState(52, 0);
}

