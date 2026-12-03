// rend-rewrite M6.16: FontPorted::drawToTexture's glyph copies in the Vulkan build. Included by
// Code/BF2/GeomMisc/FontSystem/FontSystem.cpp in place of its FontGlyphCopy.inc; not a translation
// unit of its own.
//
// A glyph from the system-memory page (the "_sys" texture, a CPU image) is uploaded into the target's
// GPU texture at the pen (texture::copyRegion), as UpdateSurface copies it. The StretchRect arm, a
// copy from the default-pool page, has no caller that reaches it (the name tags, drawToTexture's only
// caller, copy from system memory); it is logged and refused.

struct GlyphCopy
{
    dx9rend::EngineTexture* target;
    dx9rend::EngineTexture* source;
};

inline GlyphCopy glyphCopyBegin(dx9rend::EngineTexture* target, dx9rend::EngineTexture* source)
{
    GlyphCopy copy;
    copy.target = target;
    copy.source = source;
    return copy;
}

inline void glyphCopy(const GlyphCopy& copy, const RECT* glyphRect, const RECT* /*destinationRect*/,
                      const POINT* position, bool fromSystemMemory)
{
    if (!fromSystemMemory)
    {
        static unsigned int refused = 0;
        if (++refused <= 4)
        {
            std::fprintf(stderr, "[rend-vk] FontPorted::drawToTexture: a copy from the default-pool page "
                                 "is not ported; the glyph is not drawn\n");
            std::fflush(stderr);
        }
        return;
    }
    const int rect[4] = { static_cast<int>(glyphRect->left), static_cast<int>(glyphRect->top),
                          static_cast<int>(glyphRect->right), static_cast<int>(glyphRect->bottom) };
    ::rendvk::texture::copyRegion(copy.source, rect, copy.target, static_cast<int>(position->x),
                                  static_cast<int>(position->y));
}

inline void glyphCopyEnd(GlyphCopy&)
{
}
