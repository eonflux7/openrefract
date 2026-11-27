// The Swiff draw calls, moved out of SwiffRender.cpp unchanged and included by it inside its
// anonymous namespace, so that the rend-rewrite Vulkan build can include its own draw half
// (Code/RendVk/Swiff/SwiffRenderDraw.inc) in their place. Not a translation unit of its own.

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
