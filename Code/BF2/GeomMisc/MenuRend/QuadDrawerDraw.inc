// The QuadDrawer calls that set D3D9 state or use its vertex buffer, moved out of QuadDrawer.cpp
// unchanged and included by it, so that the rend-rewrite Vulkan build can include its own draw half
// (Code/RendVk/Hud/QuadDrawerDraw.inc) in their place. Not a translation unit of its own.

// The dynamic vertex buffer, in the default pool (QuadDrawer::initialize).
void* quadBufferCreate()
{
    const int savedPool = ::dice::hfe::dx9rend::bufferManagerSwapPool(0);   // default
    void* vertexBuffer = ::dice::hfe::dx9rend::bufferManagerCreateVertexBuffer(
        24576, 44, 0x208 /* DYNAMIC | WRITEONLY */, "QuadDrawer");
    ::dice::hfe::dx9rend::bufferManagerSwapPool(savedPool);
    return vertexBuffer;
}

// `--wrapper->refCount; if zero { sub_10014510; free }` - the BufferManager's tracking set holds the
// other reference, so on a live manager this only drops the QuadDrawer's (QuadDrawer::dtor).
void quadBufferRelease(void* vertexBuffer)
{
    ::dice::hfe::dx9rend::vertexBufferRelease(vertexBuffer);
}

// +14/+1C (1008AED0/1008AF10): the lookup belongs to the member Effect's
// technique map, not ShaderManager's effect cache. No null-effect guard exists.
void QuadDrawer::beginFrame()
{
    ::dice::hfe::dx9rend::effectBeginTechniqueStates(m_effect, std::string("Menu"));
    m_basePos = 0;
}

// PE 0x1008AF10
void QuadDrawer::endFrame()
{
    ::dice::hfe::dx9rend::effectEndTechniqueStates(m_effect, std::string("Menu"));
}

// Uploads texture, blend, depth and shader state. A value of -1 preserves the alpha-test setting.
// Depth -1 selects an always-pass test and disables depth writes without changing zmode.

void QuadDrawer::uploadStateParams()
{
    void* engineTex = 0;
    if (m_cachedTexture)
        engineTex = memeTextureEngineTexture(m_cachedTexture);          // +0x2C

    if (m_cachedTexture && engineTex)
    {
        paramSetValue(m_params[12], engineTex, 0);                      // TEXLAYER0
        if (m_cachedTexture2)
        {
            paramSetValue(m_params[13], memeTextureEngineTexture(m_cachedTexture2), 0);   // TEXLAYER1
            m_passIndex = 2;
        }
        else
        {
            m_passIndex = 1;
        }
    }
    else
    {
        paramSetValue(m_params[12], 0, 0);
        m_passIndex = 0;
    }

    paramSetBool(m_params[3], m_cachedBlend);                           // alphablend
    if (m_cachedBlend)
    {
        paramSetInt(m_params[4], static_cast<int>(mapBlendEnum(m_cachedDw08)));   // srcblend
        paramSetInt(m_params[5], static_cast<int>(mapBlendEnum(m_cachedDw0C)));   // destblend
    }

    if (m_cachedDw10 != 0xFFFFFFFFu)
    {
        paramSetBool(m_params[6], 1);                                   // alphatest
        paramSetInt(m_params[7], static_cast<int>(mapCmpEnum(m_cachedDw10)));     // alphafunc
        paramSetInt(m_params[8], static_cast<int>(m_cachedByte18));     // alpharef
    }

    if (m_cachedDw14 == 0xFFFFFFFFu)
    {
        paramSetInt(m_params[10], 8);                                   // zfunc = always
        paramSetBool(m_params[11], 0);                                  // zwriteenable off
    }
    else
    {
        paramSetBool(m_params[9], 1);                                   // zmode
        paramSetInt(m_params[10], static_cast<int>(mapCmpEnum(m_cachedDw14)));    // zfunc
        paramSetBool(m_params[11], 1);                                  // zwriteenable
    }

    // sub_100791E0's shared identity - built once behind a flag in the original; a local static
    // carries the same value with the same one-time shape.
    static const float kIdentity[16] =
    {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };

    dx9rend::IRenderView* const view = ::dice::hfe::dx9rend::rendererGetRenderView();
    float* const viewMatrix = view->getViewMatrixPtr()->m;
    paramSetValue(m_params[0], viewMatrix, 0);                          // matWORLD
    paramSetValue(m_params[1], kIdentity, 0);                           // matVIEW
    float* const projMatrix = view->getProjectionMatrixPtr()->m;
    paramSetValue(m_params[2], projMatrix, 0);                          // matPROJ
}

// PE 0x1008C7D0, slot +0x10. Uploads and draws queued vertices, then resets the batch; disabled or
// suspended drawing drops the batch. Uses discard or no-overwrite locking according to the
// vertex-buffer cursor, inside the "QuadDrawer" profiler scope (PE 0x1024AAA8, guard 0x1024AD10).
// Flushing while capturing emits Debug type 6 (QuadDrawer.cpp:521), fatal in retail (see
// MemeTexture::unsupportedOperation). A count of exactly 0x6000 leaves the batch untouched; only a
// larger one reports (type 1, line 562) and clears it (shipped quirk).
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

    void* dst = m_basePos
        ? ::dice::hfe::dx9rend::vertexBufferLock(m_vertexBuffer, m_basePos, count,
                                                 0x1000 /* D3DLOCK_NOOVERWRITE */)
        : ::dice::hfe::dx9rend::vertexBufferLock(m_vertexBuffer, 0, 0,
                                                 0x2000 /* D3DLOCK_DISCARD */);
    if (dst)
        ::memcpy(dst, m_vertices, 44u * count);
    ::dice::hfe::dx9rend::vertexBufferUnlock(m_vertexBuffer);

    ::dice::hfe::dx9rend::stateManagerPush();

    ::dice::hfe::dx9rend::effectSetTechniqueByName(m_effect, std::string("QuadWithTexture"));
    uploadStateParams();
    ::dice::hfe::dx9rend::effectBegin(m_effect);
    ::dice::hfe::dx9rend::effectBeginPass(m_effect, m_passIndex);

    ::dice::hfe::dx9rend::vertexBufferBindStream(m_vertexBuffer, 0);
#if defined(BF2_REND_VK)
    quadvk::draw(m_vertices, count / 3u * 3u, m_passIndex, m_cachedTexture, m_cachedTexture2);
#else
    ::dice::hfe::dx9rend::rendererDrawPrimitive(count / 3u, 4u /* D3DPT_TRIANGLELIST */,
                                                m_basePos);
#endif

    m_basePos += count;
    m_vertexCount = 0;

    ::dice::hfe::dx9rend::effectEnd(m_effect);
    ::dice::hfe::dx9rend::stateManagerPop();
    dx9rend::QueueProfiler::end();
}
