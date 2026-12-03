// FontPorted::drawToTexture's copies of its glyphs into the target texture, the D3D9 statements of
// the shipped body moved here unchanged (the level-surface fetches, UpdateSurface or StretchRect,
// and the releases). Included by FontSystem.cpp, not a translation unit of its own. The Vulkan build
// includes RendVk/Font/FontGlyphCopy.inc in its place (rend-rewrite M6.16).

// The target's and the source's first-level surfaces, fetched in that order.
struct GlyphCopy
{
    IDirect3DSurface9* destination;
    IDirect3DSurface9* source;
};

inline GlyphCopy glyphCopyBegin(dx9rend::EngineTexture* target, dx9rend::EngineTexture* source)
{
    GlyphCopy copy;
    copy.destination = dx9rend::textureGetLevelSurface(target, 0, 0x7FFFFFFFu);   // sub_10014950
    copy.source = dx9rend::textureGetLevelSurface(source, 0, 0x7FFFFFFFu);
    return copy;
}

// One glyph: from system memory with UpdateSurface to `position`, else with StretchRect.
inline void glyphCopy(const GlyphCopy& copy, const RECT* glyphRect, const RECT* destinationRect,
                      const POINT* position, bool fromSystemMemory)
{
    IDirect3DDevice9* const device = static_cast<IDirect3DDevice9*>(dx9rend::renderDevice());
    if (fromSystemMemory)
        device->UpdateSurface(copy.source, glyphRect, copy.destination, position);
    else
        device->StretchRect(copy.source, glyphRect, copy.destination, destinationRect,
                            D3DTEXF_POINT);
}

inline void glyphCopyEnd(GlyphCopy& copy)
{
    copy.source->Release();
    copy.destination->Release();
}
