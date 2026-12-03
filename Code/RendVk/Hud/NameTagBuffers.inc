// rend-rewrite M6.15: the name tags' vertex and index buffers in CPU memory, and since M6.16 their
// texture copies (ntUpdateSurface, at the end). Included by
// Code/BF2/Geom/NameTagRenderer.cpp inside its anonymous namespace in place of the buffer manager's
// calls (ntVertexLock and the rest, there), which NameTagRendererDraw.inl uses too. Not a translation
// unit of its own.
//
// A lock returns the memory from its first element; the name tags' draw (NameTagDraw.inc) reads it
// back. A buffer counts the references the renderer takes, starting with the creator's: the buffer
// manager's tracking-set reference has no counterpart, so the renderer's last release frees the
// buffer, where the D3D9 build leaves it to the manager's removal.

struct NtCpuBuffer
{
    NtCpuBuffer(unsigned int count, unsigned int stride) : data(count, stride) {}
    ::rendvk::draw2d::CpuBuffer data;
    int references = 1;
};

inline NtCpuBuffer* ntCpuBuffer(void* buffer)
{
    return static_cast<NtCpuBuffer*>(buffer);
}

inline void* ntCreateVertexBuffer(unsigned int count, unsigned int stride, unsigned int, const char*)
{
    return new NtCpuBuffer(count, stride);
}
// 16-bit indices (the renderer's only format, D3DFMT_INDEX16).
inline void* ntCreateIndexBuffer(unsigned int count, unsigned int, unsigned int)
{
    return new NtCpuBuffer(count, 2);
}
inline void* ntVertexLock(void* vb, unsigned int first, unsigned int, unsigned int)
{
    return vb ? ntCpuBuffer(vb)->data.at(first) : 0;
}
inline void ntVertexUnlock(void*)
{
}
inline int ntVertexReleaseReference(void* vb)
{
    const int remaining = --ntCpuBuffer(vb)->references;
    if (!remaining)
        delete ntCpuBuffer(vb);
    return remaining;
}
inline void ntVertexRelease(void* vb)
{
    ntVertexReleaseReference(vb);
}
// Only reached for a buffer another reference keeps; nothing tracks it here.
inline void ntRemoveVertexBuffer(void*)
{
}
inline void* ntIndexLock(void* ib, unsigned int first, unsigned int count, unsigned int flags)
{
    return ntVertexLock(ib, first, count, flags);
}
inline void ntIndexUnlock(void*)
{
}
inline void ntIndexRelease(void* ib)
{
    ntVertexReleaseReference(ib);
}

// rend-rewrite M6.16: the copy of a system-memory texture's rectangle (the blank row, a rank icon)
// into the name texture's GPU texture, as UpdateSurface makes it (texture::copyRegion).
inline void ntUpdateSurface(dx9rend::EngineTexture* source, const RECT* rect,
                            dx9rend::EngineTexture* target, const POINT* point, bool copy)
{
    if (!copy)
        return;
    int bounds[4];
    if (rect)
    {
        bounds[0] = static_cast<int>(rect->left);
        bounds[1] = static_cast<int>(rect->top);
        bounds[2] = static_cast<int>(rect->right);
        bounds[3] = static_cast<int>(rect->bottom);
    }
    ::rendvk::texture::copyRegion(source, rect ? bounds : nullptr, target, static_cast<int>(point->x),
                                  static_cast<int>(point->y));
}
