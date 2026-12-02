// Post-processing settings and device/event-listener owner. [INFERRED] source placement.
// The published singleton is the owner's third interface (owner+8 on x86); preserve that adjustment.
// [CHOSEN] named storage wraps the fixed owner layout. Also here: the mode selector (dword_1023F3D8)
// and its night-vision / TV presets. Those bodies, which the Vulkan flavour builds too, are in
// PostProductionFrameWorkShared.inc; this file adds the D3D9 flavour's effect, helper textures and
// draw (rend-rewrite M6.10 split, bodies unchanged).
//
// BF2Render.cpp declares and uses these:
//   unsigned int postProductionFrameWorkOwnerSize();      // the owner allocation size
//   void* postProductionFrameWorkOwnerCtor(void* mem);
//   void* postProductionFrameWorkInterface(void* owner);   // the published subobject
//   void  postProductionFrameWorkOwnerDetach(void* owner);
//   bool  postProductionFrameWorkIsActive();               // sub_1004F1C0 on the published owner
// and the frame passes and console accessors declared in PostProductionFrameWork.h.

#ifdef BF2_IMAGE_RENDDX9
#if !defined(_MSC_VER)
// [CHOSEN, not recovered] Signatures of the existing native post-production callers.
#include "../RendMisc/NativePostProductionSlots.h"
#endif
#if !defined(_MSC_VER)
// [CHOSEN, not recovered] Compiler-typed native table entries.
#include "../../RendDX9Abi/NativeVtable.h"
#include "../Game/IEventListener.h"
#endif

#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/ModuleCommon.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/PluginEntry.h"   // classManager, for the mode selector's HudManager
#include "../../RendDX9Abi/D3dx9Sdk.h"     // D3DXCreateTexture / D3DXSaveTextureToFileA, PE 0x1004F3A0
#include <string>
#include "RendDX9Base.h"
#include "Texture.h"          // textureReleaseRef for the listener's lost slot
#include "PostProductionFrameWork.h"
#include "ShaderParameter.h"
#include "../Geom/Terrain.h"
#include "../Core/EventManager.h"
#include "../GeomMisc/FSQuadDrawer.h"
#include "../RendMisc/IRenderView.h"
#include "../Menu/BF2HudManager.h"          // the mode selector's vehicle-HUD query
#include "../Menu/HudVehicleInformation.h"
#if !defined(_M_IX86)
#include "../Platform/X87Compat.h"
#endif

#include <new>
#include <deque>
#include <cmath>
#include <cstdlib>
#include <stddef.h>
#include <string.h>

#if defined(_MSC_VER)
extern "C" int __cdecl _purecall();
#else
extern "C" void __cxa_pure_virtual();
#endif

namespace dice {
namespace hfe {
namespace geom {
// XpLightManager.cpp - the render-target selector with level 0 and face 0x7FFFFFFF.
void lightManagerSetRenderTargetTexture(unsigned int index, dx9rend::EngineTexture* texture);
}
namespace dx9rend {

// Defined in BF2Render.cpp.
extern IBase* g_PostProductionFrameWorkOwner;
extern IBase* g_Renderer;                      // dword_1023D098, the device at +0x0C
void rendererPostReselectTarget();             // sub_10028070
extern void* g_shaderManager;                  // ShaderManager.cpp, dword_1023B97C
extern void* g_renderTargetSystem;             // RenderQueues.cpp, dword_1023F3D8
bool renderQueueHasEntries(unsigned int slotByteOffset);
void renderQueueFlush(unsigned int slotByteOffset, int flushArg);
void postProductionFrameWorkOwnerDetach(void* owner);

#include "PostProductionFrameWorkShared.inc"

namespace {

// PE 0x1005016D..0x1005068F, in the constructor between the noise-texture name and the
// ECGameLogic registration.
void ownerAcquireEffect(PostProductionOwner* o)
{
    // PE 0x1005016D..0x1005068F: the effect (sub_10022EF0), then one counted handle per semantic
    // (sub_1001E420) in this order.
    o->effect = shaderManagerGetEffect(g_shaderManager, "mods/xpack/Shaders/PostProduction_nv3x");
    static const struct { unsigned int offset; const char* semantic; } kParameters[29] =
    {
        { 0x17C, "TEXLAYER0" }, { 0x180, "TEXLAYER1" }, { 0x184, "TEXLAYER2" },
        { 0x188, "TEXLAYER3" }, { 0x18C, "TEXLAYER4" }, { 0x190, "TEXLAYER5" },
        { 0x194, "TEXLAYER6" }, { 0x198, "BACKBUFFERLERPBIAS" }, { 0x19C, "SAMPLEOFFSET" },
        { 0x1A8, "FRACTIME" }, { 0x1AC, "FRACTIME256" }, { 0x1B0, "FRACSINE" },
        { 0x1B4, "INTERFERENCE" }, { 0x1B8, "DISTORTIONROLL" }, { 0x1BC, "DISTORTIONFREQ" },
        { 0x1C0, "DISTORTIONSCALE" }, { 0x1C4, "TVGRANULARITY" }, { 0x1C8, "TVAMBIENT" },
        { 0x1CC, "GLOWSTRENGTH" }, { 0x1A0, "FOGCOLOR" }, { 0x1A4, "FOGSTARTANDEND" },
        { 0x1D0, "TVCOLOR" }, { 0x1D4, "NIGHTFILTER_NOISE_STRENGTH" },
        { 0x1D8, "NIGHTFILTER_NOISE" }, { 0x1DC, "NIGHTFILTER_BLUR" },
        { 0x1E0, "NIGHTFILTER_MONO" }, { 0x1E4, "DELTAU" }, { 0x1E8, "DELTAV" },
        { 0x1EC, "DISPLACEMENT" },
    };
    for (unsigned int i = 0; i != 29; ++i)
        o->effectParameters[(kParameters[i].offset - 0x17C) / 4] =
            effectGetShaderParameterTyped(effectOf(o), std::string(kParameters[i].semantic));
}

// PE 0x100506A3..0x10050708, in the constructor after the ECGameLogic registration.
void ownerAcquireHelperTextures(PostProductionOwner* o)
{
    // PE 0x100506A3..0x10050708: the three helper textures by name (sub_10019260).
    o->helperTextures[0] = static_cast<EngineTexture*>(
        textureManagerGetTexture(std::string("common/textures/noise")));
    o->helperTextures[1] = static_cast<EngineTexture*>(
        textureManagerGetTexture(std::string("common/textures/random")));
    o->helperTextures[2] = static_cast<EngineTexture*>(
        textureManagerGetTexture(std::string("common/textures/sine")));
}

// PE 0x10050830, in the detach after the noise texture: the helper textures, the parameter
// handles and the effect.
void ownerReleaseDrawResources(PostProductionOwner* o)
{
    EngineTexture* texture;
    for (unsigned int i = 0; i != 3; ++i)
    {
        texture = o->helperTextures[i];
        textureReleaseRef(texture);
    }

    // The handle order is deliberately neither ascending nor reverse construction order.
    static const unsigned char parameterOrder[29] =
    {
        6, 5, 4, 3, 2, 1, 0, 7, 8, 20, 9, 10, 11, 12, 13,
        14, 15, 17, 16, 18, 19, 21, 22, 23, 24, 25, 26, 27, 28
    };
    for (unsigned int i = 0; i != 29; ++i)
    {
        ParameterOwner* parameter = static_cast<ParameterOwner*>(
            o->effectParameters[parameterOrder[i]]);
        if (parameter)
            parameter->release();
    }
    if (o->effect)
        static_cast<IBase*>(o->effect)->release();
}

} // anonymous namespace

// PE 0x1004F3A0. Unreachable in 1.50 (and in RendDX9_r, PostProductionFrameWork.cpp): no code or
// data references. A content tool: a 256x256 dynamic A8R8G8B8 texture in the default pool whose
// texel (x, y) is 0xFF00GGBB with BB = sin(y * 2pi/256) * 127 + 128 and GG = cos(x * 2pi/256) *
// 127 + 128 (truncated), locked with D3DLOCK_DISCARD and written row by row at Pitch / 4 dwords,
// saved as DDS to "mods/xpack/common/textures/Sine.dds", released, and then
// "common/textures/sine" loaded through the TextureManager. No HRESULT is tested (RendDX9_r
// asserts each one). [INFERRED] name. [CHOSEN, not recovered] Return type: the listing leaves the
// TextureManager's answer in eax at the `ret`, which a void body would leave too; no caller in any
// image exposes which, so the answer is returned.
void* postProductionCreateSineTexture()
{
    IDirect3DDevice9* const device = reinterpret_cast<RendDX9Base*>(g_Renderer)->device;
    IDirect3DTexture9* texture = 0;
    D3DXCreateTexture(device, 0x100, 0x100, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                      &texture);
    D3DLOCKED_RECT locked;
    texture->LockRect(0, &locked, 0, D3DLOCK_DISCARD);
    const float kStep = 0.0245436933f;                       // 0x3CC90FDB, 2pi / 256
    for (int y = 0; y < 0x100; ++y)
    {
#if !defined(_MSC_VER)
        // [CHOSEN, not recovered] fsin and the scale stay in the x87 register before _ftol2.
        const unsigned int blue = static_cast<unsigned int>(bf2x87::toIntTruncate(bf2x87::add(
            bf2x87::mul(bf2x87::sinValue(bf2x87::mul(bf2x87::wide(y), bf2x87::wide(kStep))),
                        bf2x87::wide(127.0f)),
            bf2x87::wide(128.0f)))) & 0xFFu;
#else
        const unsigned int blue = static_cast<unsigned int>(static_cast<int>(
            std::sin(static_cast<double>(y) * kStep) * 127.0 + 128.0)) & 0xFFu;
#endif
        for (int x = 0; x < 0x100; ++x)
        {
#if !defined(_MSC_VER)
            const unsigned int green = static_cast<unsigned int>(bf2x87::toIntTruncate(bf2x87::add(
                bf2x87::mul(bf2x87::cosValue(bf2x87::mul(bf2x87::wide(x), bf2x87::wide(kStep))),
                            bf2x87::wide(127.0f)),
                bf2x87::wide(128.0f)))) & 0xFFu;
#else
            const unsigned int green = static_cast<unsigned int>(static_cast<int>(
                std::cos(static_cast<double>(x) * kStep) * 127.0 + 128.0)) & 0xFFu;
#endif
            static_cast<unsigned int*>(locked.pBits)[locked.Pitch / 4 * y + x] =
                ((green | 0xFFFF0000u) << 8) | blue;
        }
    }
    texture->UnlockRect(0);
    D3DXSaveTextureToFileA("mods/xpack/common/textures/Sine.dds", D3DXIFF_DDS, texture, 0);
    texture->Release();
    return textureManagerGetTexture(std::string("common/textures/sine"));
}

// sub_1004F210 - before the scene: clear the glow-queued (+0x25) and +0xF8 bytes, draw the scene
// into the scene target (the back buffer when multisampled; the composite resolves it) and clear
// its colour to black.
void postProductionPrepare()
{
    PostProductionOwner* const o = publishedOwner();
    Bt<0xF8>(o) = 0;
    Bt<0x25>(o) = 0;
    rendererPostSetTarget(rendererPostMultisampleActive() ? 0 : rendererPostSceneTexture());
    stateManagerClear(D3DCLEAR_TARGET, 0, 1.0f, 0);                          // sub_100057E0
}

// PE 0x1004FCD0 - renderFrame's glow pass after the sky: with glow on (+0x24) and an enabled,
// non-empty RSMTGlow queue (render-queue table +0x80; queue +0x288, entries +0x27C..+0x280), mark
// the glow queued (+0x25), clear +0x7A4 through FSQuadDrawer pass 32 (sub_10085CF0(0x20, +0x7A4,
// 0, 1, 0, 0)) and flush the queue (slot +0x08 with 1). Only renderScene sets +0x24.
void postProductionPass()
{
    PostProductionOwner* const o = publishedOwner();
    if (Bt<0x24>(o) && renderQueueHasEntries(0x80))
    {
        Bt<0x25>(o) = 1;
        geom::fsQuadDrawerSourcePass(0x20, rendererPostHistoryTexture((0x7A4 - 0x778) / 4),
                                     false, true, 0, 0);
        renderQueueFlush(0x80, 1);
    }
}

namespace {

// The Renderer's render-path target at retail offset `Off` (+0x788 the scene, +0x7A0..+0x7AC the
// four post-production work targets).
template<unsigned int Off> EngineTexture* target()
{
    static_assert(Off >= 0x778 && (Off - 0x778) % 4 == 0, "not a render-path target slot");
    return rendererPostHistoryTexture((Off - 0x778) / 4);
}

// sub_1004EC30 - the glow source: unless the distortion pass already built it this frame (+0xF8),
// scale the scene down twice (passes 43 and 42, +0x788 -> +0x7A0 -> +0x7A4) and mark it built;
// then pass 30 into +0x7AC.
void buildGlowSource(PostProductionOwner* o)
{
    stateManagerPush();
    if (!Bt<0xF8>(o))
    {
        geom::fsQuadDrawerTexturePass(0x2B, target<0x788>(), target<0x7A0>(), false, 0);
        geom::fsQuadDrawerTexturePass(0x2A, target<0x7A0>(), target<0x7A4>(), false, 0);
        Bt<0xF8>(o) = 1;
    }
    geom::fsQuadDrawerTexturePass(0x1E, target<0x7A4>(), target<0x7AC>(), false, 0);
    stateManagerPop();
}

// sub_1004ECD0 - blur the glow horizontally and vertically (passes 25 and 26 through +0x7A0) and
// add it onto the scene target (pass 19).
void compositeGlow()
{
    stateManagerPush();
    geom::fsQuadDrawerTexturePass(0x19, target<0x7AC>(), target<0x7A0>(), false, 0);
    geom::fsQuadDrawerTexturePass(0x1A, target<0x7A0>(), target<0x7AC>(), false, 0);
    geom::fsQuadDrawerTexturePass(0x13, target<0x7AC>(), target<0x788>(), false, 0);
    stateManagerPop();
}

// sub_1004F510 - the glow composite, with multisampling off for its duration.
void drawGlowComposite(PostProductionOwner* o)
{
    if (rendererPostMultisampleActive())
        stateManagerSetRenderStatePersistent(D3DRS_MULTISAMPLEANTIALIAS, 0);
    buildGlowSource(o);
    compositeGlow();
    if (rendererPostMultisampleActive())
        stateManagerSetRenderStatePersistent(D3DRS_MULTISAMPLEANTIALIAS, 1);
}

// sub_1004ED60 - the night-vision distortion: on its first frame (+0xDC) seed the work target
// +0x7A8 from the scene (pass 44); hand the blur strength (+0xD8) to the FSQuadDrawer settings;
// scale the scene down (passes 43, 42; marks the glow source built, +0xF8), run pass 29 into
// +0x7A8, with glow queued (+0x25) passes 30 and 33, then 25, 26, 35 and 37 through +0x7AC /
// +0x7A4, and pass 34 back over the scene target. The pass semantics are the shader's.
void drawDistortion(PostProductionOwner* o)
{
    stateManagerPush();
    if (Bt<0xDC>(o))
    {
        geom::fsQuadDrawerTexturePass(0x2C, target<0x788>(), target<0x7A8>(), false, 0);
        Bt<0xDC>(o) = 0;
    }
    geom::fsQuadDrawerSetBlurStrength(F<0xD8>(o));
    geom::fsQuadDrawerTexturePass(0x2B, target<0x788>(), target<0x7A0>(), false, 0);
    geom::fsQuadDrawerTexturePass(0x2A, target<0x7A0>(), target<0x7A4>(), false, 0);
    Bt<0xF8>(o) = 1;
    geom::fsQuadDrawerTexturePass(0x1D, target<0x7A4>(), target<0x7A8>(), false, 0);
    if (Bt<0x25>(o))
    {
        geom::fsQuadDrawerTexturePass(0x1E, target<0x7A4>(), target<0x7AC>(), false, 0);
        geom::fsQuadDrawerTexturePass(0x21, target<0x7AC>(), target<0x7A8>(), false, 0);
    }
    geom::fsQuadDrawerTexturePass(0x19, target<0x7A8>(), target<0x7AC>(), false, 0);
    geom::fsQuadDrawerTexturePass(0x1A, target<0x7AC>(), target<0x7A4>(), false, 0);
    geom::fsQuadDrawerTexturePass(0x23, target<0x7A4>(), target<0x7AC>(), false, 0);
    geom::fsQuadDrawerTexturePass(0x25, target<0x7AC>(), target<0x7A4>(), false, 0);
    geom::fsQuadDrawerTexturePass(0x22, target<0x7A4>(), target<0x788>(), false, 0);
    stateManagerPop();
}

// sub_1004E970 - the gas mask ("WaveDistortion"), while the blend (+0xE0) is above zero: on its
// first frame (+0xE4) seed +0x7B8 from the scene; blur that (pass 18 on RAPATH above 1, else the
// 15x15 pair 11 / 12 through +0x7B0) into +0x7B4; capture the scene into +0x7B8 again; then draw
// the wave distortion over the scene target, its texel step scaled by the blend, and restore the
// caller's render target. Neither the saved target nor the view is null-tested.
void drawGasMask(PostProductionOwner* o)
{
    IDirect3DSurface9* const saved = stateManagerGetRenderTarget(0);   // sub_10025A70(0)
    saved->AddRef();
    stateManagerPush();
    if (Bt<0xE4>(o))
    {
        geom::fsQuadDrawerTexturePass(9, target<0x788>(), target<0x7B8>(), false, 0);
        Bt<0xE4>(o) = 0;
    }
    const int raPath = static_cast<int>(rendererRaPath());           // renderer +0x6CC
    if (raPath > 1)
    {
        geom::fsQuadDrawerTexturePass(0x12, target<0x7B8>(), target<0x7B4>(), false, 0);
    }
    else
    {
        geom::fsQuadDrawerTexturePass(0x0B, target<0x7B8>(), target<0x7B0>(), false, 0);
        geom::fsQuadDrawerTexturePass(0x0C, target<0x7B0>(), target<0x7B4>(), false, 0);
    }
    geom::fsQuadDrawerTexturePass(9, target<0x788>(), target<0x7B8>(), false, 0);
    geom::lightManagerSetRenderTargetTexture(0, target<0x788>());     // sub_10005920

    effectSetTechniqueByName(o->effect, std::string("WaveDistortion"));
    effectBegin(o->effect);
    const float time = static_cast<float>(rendererPostTime());
    const float* const viewport = rendererGetRenderView()->getViewport();   // +0x48, +0x14
    const float fraction = static_cast<float>(
        std::fmod(static_cast<double>(time) * 0.3f, 1.0));
    if (raPath > 1)
        parameterAt<0x180>(o)->setValue(o->helperTextures[2], 0);      // TEXLAYER1: sine
    parameterAt<0x17C>(o)->setValue(target<0x7B4>(), 0);               // TEXLAYER0
    const double strength = static_cast<double>(F<0xE0>(o)) * 10.0f;
    parameterAt<0x1E4>(o)->setFloat(static_cast<float>(
        1.0f / (static_cast<double>(viewport[2]) * 0.25f) * strength));     // DELTAU
    parameterAt<0x1E8>(o)->setFloat(static_cast<float>(
        1.0f / (static_cast<double>(viewport[3]) * 0.25f) * strength));     // DELTAV
    parameterAt<0x198>(o)->setValue(&F<0xE0>(o), 0);                   // BACKBUFFERLERPBIAS
    parameterAt<0x1A8>(o)->setFloat(fraction);                         // FRACTIME
    effectBeginPass(o->effect, 0);
    geom::fsQuadDrawerDrawCurrentEffect(raPath > 1 ? 1u : 0u);
    effectEnd(o->effect);
    stateManagerPop();
    stateManagerSetRenderTarget(0, saved);                            // StateManager +0x60
    saved->Release();
}

// dword_10238668 (.data, initially 17): the next history target the flashbang captures into,
// cycling through 17..20. [INFERRED] name.
unsigned int g_flashbangCaptureTarget = 17;

// sub_10050AE0 - the flashbang, while +0xFA is set. The FSQuadDrawer settings are swapped for the
// flashbang's own (glow weights from the two 3x3 matrices +0x108 / +0x12C, high-pass gate 0.2,
// blur strength +0x100) and restored at the end. A new flash (+0xF9) restarts the history with
// four copies of target 17. Every 0.05 (+0xFC accumulates renderer +0x5E8) one more frame is
// captured into the history through passes 9, 41, 25 and 26. The "Flashbang" technique then blends
// the four history targets over the scene with BACKBUFFERLERPBIAS = +0x104.
void drawFlashbang(PostProductionOwner* o)
{
    stateManagerPush();
    IDirect3DSurface9* const saved = stateManagerGetRenderTarget(0);   // sub_10025A70(0)
    saved->AddRef();

    const geom::FSQuadDrawerSettings original = geom::fsQuadDrawerGetSettings();   // sub_100845F0
    geom::FSQuadDrawerSettings flash;
    memcpy(&flash.weights[0], scalarBytes<0x108, 0x24>(o), 0x24);
    memcpy(&flash.weights[9], scalarBytes<0x12C, 0x24>(o), 0x24);
    flash.highPassGate = 0.2f;
    copyWord(&flash.blurStrength, &U<0x100>(o));
    geom::fsQuadDrawerSetSettings(flash);                             // sub_10084E60

    std::deque<unsigned int>& history = targetHistory(o);
    if (Bt<0xF9>(o))
    {
        g_flashbangCaptureTarget = 17;
        Bt<0xF9>(o) = 0;
        U<0xFC>(o) = 0x3D4CCCCDu;                                     // 0.05
        history.clear();                                              // sub_100514B0
        for (int i = 4; i != 0; --i)
            history.push_front(g_flashbangCaptureTarget);             // sub_10051740
    }
    // `fst` keeps the unrounded sum for the compare; NaN does not capture.
    const double elapsed = rendererTailDouble(0x5E8) + F<0xFC>(o);
    F<0xFC>(o) = static_cast<float>(elapsed);
    if (elapsed >= 0.05f)
    {
        EngineTexture* const capture = rendererPostHistoryTexture(g_flashbangCaptureTarget);
        geom::fsQuadDrawerTexturePass(9, target<0x788>(), capture, false, 0);
        geom::fsQuadDrawerTexturePass(0x29, rendererPostHistoryTexture(g_flashbangCaptureTarget),
                                      target<0x7A4>(), false, 0);
        geom::fsQuadDrawerTexturePass(0x19, target<0x7A4>(), target<0x7AC>(), false, 0);
        geom::fsQuadDrawerTexturePass(0x1A, target<0x7AC>(),
                                      rendererPostHistoryTexture(g_flashbangCaptureTarget), false, 0);
        const unsigned int id = g_flashbangCaptureTarget++;
        history.push_front(id);
        if (static_cast<int>(g_flashbangCaptureTarget) > 20)
            g_flashbangCaptureTarget = 17;
        if (!history.empty())
            history.pop_back();
        U<0xFC>(o) = 0;
    }

    geom::lightManagerSetRenderTargetTexture(0, target<0x788>());     // sub_10005920
    effectSetTechniqueByName(o->effect, std::string("Flashbang"));
    effectBegin(o->effect);
    parameterAt<0x17C>(o)->setValue(rendererPostHistoryTexture(history[0]), 0);
    parameterAt<0x180>(o)->setValue(rendererPostHistoryTexture(history[1]), 0);
    parameterAt<0x184>(o)->setValue(rendererPostHistoryTexture(history[2]), 0);
    parameterAt<0x188>(o)->setValue(rendererPostHistoryTexture(history[3]), 0);
    parameterAt<0x198>(o)->setValue(&F<0x104>(o), 0);                 // BACKBUFFERLERPBIAS
    effectBeginPass(o->effect, 0);
    geom::fsQuadDrawerDrawCurrentEffect();
    effectEnd(o->effect);
    geom::fsQuadDrawerSetSettings(original);
    stateManagerPop();
    stateManagerSetRenderTarget(0, saved);                            // StateManager +0x60
    saved->Release();
}

// sub_10050EE0 - capture the scene into the next quarter-size history target (17 + the +0x14
// cursor), push its id to the front of the four-entry history and advance the counters; +0x18
// becomes 1 once four frames are held. Without an FSQuadDrawer only the frame count (+0x10) moves.
void captureTinnitusFrame(PostProductionOwner* o)
{
    if (!geom::g_FSQuadDrawer)
    {
        ++U<0x10>(o);
        return;
    }
    const unsigned int id = U<0x14>(o) + 17;
    geom::fsQuadDrawerCaptureTinnitus(rendererPostSceneTexture(), rendererPostHistoryTexture(id));
    std::deque<unsigned int>& history = targetHistory(o);
    history.push_front(id);                                                   // sub_10051740
    if (history.size() > 4)
        history.pop_back();
    ++U<0x14>(o);
    ++U<0x10>(o);
    if (U<0x14>(o) >= 4)
    {
        Bt<0x18>(o) = 1;
        U<0x14>(o) = 0;
    }
}

// sub_10050F80 - the tinnitus pass. Without the effect, during a flashbang (+0xFA) or once the
// frame count reaches its end (+0x10 >= +0x1C) the effect stops (state 2). Otherwise the frame is
// captured and, once four are held, blended from the history targets with the remaining-time bias
// and the half-texel offset difference between the full and quarter sizes.
bool drawTinnitus(PostProductionOwner* o)
{
    if (!o->effect || Bt<0xFA>(o) || U<0x10>(o) >= U<0x1C>(o))
    {
        o->tinnitus.state = 2;
        return false;
    }
    captureTinnitusFrame(o);
    if (!Bt<0x18>(o))
        return false;

    // FSQuadDrawer sub_10083D60: 0.5 / (unsigned short)size.
    const float* const viewport = rendererGetRenderView()->getViewport();
    const unsigned short width  = static_cast<unsigned short>(static_cast<int>(viewport[2]));
    const unsigned short height = static_cast<unsigned short>(static_cast<int>(viewport[3]));
    float offset[2];
    const float halfWidth = static_cast<float>(0.5 / width);
    offset[0] = static_cast<float>(halfWidth - 0.5 / static_cast<unsigned short>(width >> 2));
    const float halfHeight = static_cast<float>(0.5 / height);
    offset[1] = static_cast<float>(halfHeight - 0.5 / static_cast<unsigned short>(height >> 2));
    const float bias = static_cast<float>(
        static_cast<double>(U<0x1C>(o) - U<0x10>(o)) / F<0x20>(o));

    stateManagerPush();
    effectSetTechniqueByName(o->effect, std::string("Tinnitus"));
    effectBegin(o->effect);
    const std::deque<unsigned int>& history = targetHistory(o);
    parameterAt<0x17C>(o)->setValue(rendererPostHistoryTexture(history[0]), 0);
    parameterAt<0x180>(o)->setValue(rendererPostHistoryTexture(history[1]), 0);
    parameterAt<0x184>(o)->setValue(rendererPostHistoryTexture(history[2]), 0);
    parameterAt<0x188>(o)->setValue(rendererPostHistoryTexture(history[3]), 0);
    parameterAt<0x198>(o)->setValue(&bias, 0);                        // BACKBUFFERLERPBIAS
    parameterAt<0x19C>(o)->setValue(offset, 0);                       // SAMPLEOFFSET
    effectBeginPass(o->effect, 0);
    geom::fsQuadDrawerDrawCurrentEffect();                            // sub_10085CB0(0)
    effectEnd(o->effect);
    stateManagerPop();
    return true;
}

// sub_1004F980 - the TV pass straight into the back buffer: the scene, noise and random textures,
// the TV colour, the time fractions, the six TV scalars (+0xA8..+0xBC) and a random texel
// displacement in the random texture.
void drawTV(PostProductionOwner* o)
{
    stateManagerPush();
    rendererPostSelectBackBuffer();                                   // sub_10005920(0, 0, ...)
    // +0xD0 is the night-vision preset's gradient texture (sub_1004DD40 copies it from the preset's
    // +4, which nothing in the image ever sets, so in practice it stays null).
    EngineTexture* const gradient = gradientTexture(o);
    if (gradient)
    {
        effectSetTechniqueByName(o->effect, std::string("TVEffect_Gradient_Tex"));
        parameterAt<0x188>(o)->setValue(gradient, 0);                // TEXLAYER3
    }
    else
    {
        effectSetTechniqueByName(o->effect, std::string("TVEffect"));
    }
    effectBegin(o->effect);
    parameterAt<0x17C>(o)->setValue(rendererPostSceneTexture(), 0);
    parameterAt<0x180>(o)->setValue(o->helperTextures[0], 0);         // noise
    EngineTexture* const random = o->helperTextures[1];
    parameterAt<0x184>(o)->setValue(random, 0);
    parameterAt<0x1D0>(o)->setValue(scalarBytes<0xC4, 12>(o), 0);     // TVCOLOR

    // fmod(time * 0.1f, 1.0) as a float; then its 256 multiple's fraction and sin(2 pi t).
    const float fraction = static_cast<float>(std::fmod(rendererPostTime() * 0.1f, 1.0));
    parameterAt<0x1A8>(o)->setFloat(fraction);
    const double scaled = static_cast<double>(fraction) * 256.0f;
    parameterAt<0x1AC>(o)->setFloat(static_cast<float>(scaled - static_cast<int>(scaled)));
    parameterAt<0x1B0>(o)->setFloat(
        static_cast<float>(std::sin(static_cast<double>(fraction) * 6.28318548f)));
    parameterAt<0x1B4>(o)->setFloat(F<0xA8>(o));                      // INTERFERENCE
    parameterAt<0x1B8>(o)->setFloat(F<0xAC>(o));                      // DISTORTIONROLL
    parameterAt<0x1BC>(o)->setFloat(F<0xB0>(o));                      // DISTORTIONFREQ
    parameterAt<0x1C0>(o)->setFloat(F<0xB4>(o));                      // DISTORTIONSCALE
    parameterAt<0x1C4>(o)->setFloat(F<0xB8>(o));                      // TVGRANULARITY
    parameterAt<0x1C8>(o)->setFloat(F<0xBC>(o));                      // TVAMBIENT

    const unsigned int* const dims = textureDims(random);             // sub_10014940
    float displacement[2];
    displacement[0] = static_cast<float>(static_cast<double>(static_cast<unsigned int>(std::rand())
                                                             % dims[0]) / dims[0]);
    displacement[1] = static_cast<float>(static_cast<double>(static_cast<unsigned int>(std::rand())
                                                             % dims[1]) / dims[1]);
    parameterAt<0x1EC>(o)->setValue(displacement, 0);                 // DISPLACEMENT
    effectBeginPass(o->effect, 0);
    geom::fsQuadDrawerDrawCurrentEffect();
    effectEnd(o->effect);
    stateManagerPop();
}

// sub_100511E0 - the passes of the composite, in order; true while the scene still has to be
// copied to the back buffer.
bool drawPostProduction(PostProductionOwner* o)
{
    bool copyScene = true;
    if (Bt<0xD4>(o))
        drawDistortion(o);                                            // sub_1004ED60
    else if (Bt<0x25>(o))
        drawGlowComposite(o);                                         // sub_1004F510
    if (Bt<0xFA>(o))
        drawFlashbang(o);                                             // sub_10050AE0
    if (F<0xE0>(o) > 0.0f)
        drawGasMask(o);                                               // sub_1004E970
    if (o->tinnitus.state == 1)
    {
        if (rendererPostMultisampleActive())
        {
            copyScene = false;
            rendererPostSetTarget(0);
        }
        drawTinnitus(o);
    }
    if (Bt<0x27>(o))
    {
        copyScene = false;
        drawTV(o);
    }
    // The noise texture (+0x200) over the scene target while the scene is still to be copied
    // (sub_100859F0), else straight over the back buffer (sub_10085CF0).
    EngineTexture* const noise = o->noiseTexture;
    if (noise)
    {
        if (copyScene)
            geom::fsQuadDrawerTexturePass(1, noise, target<0x788>(), true, 0);
        else
            geom::fsQuadDrawerSourcePass(1, noise, true, true, 0, 0);
    }
    return copyScene;
}

} // anonymous namespace

// sub_100512C0 - the composite after the first-person queues: with multisampling off for its
// duration, resolve the back buffer into the scene target (sub_1004F260), run the passes, copy
// the scene to the back buffer unless a pass already drew there (FSQuadDrawer sub_10085CF0(0,
// renderer +0x788, 1, 1, 0, 0)), and release the retained target.
void postProductionFinish()
{
    PostProductionOwner* const o = publishedOwner();
    if (rendererPostMultisampleActive())
    {
        stateManagerSetRenderStatePersistent(D3DRS_MULTISAMPLEANTIALIAS, 0);
        rendererPostResolveScene();
    }
    if (drawPostProduction(o))
        geom::fsQuadDrawerBlitToBackBuffer(rendererPostSceneTexture());
    if (rendererPostMultisampleActive())
        stateManagerSetRenderStatePersistent(D3DRS_MULTISAMPLEANTIALIAS, 1);
    rendererPostSetTarget(0);
}

// sub_1004EF80 - renderScene's glow pass after the sky, with glow on (+0x24): the scene's glow
// material ("GlowMaterial", GLOWSTRENGTH +0xC0) into +0x7A4, two rounds of the 15x15 blur
// (passes 11 and 12 through +0x7A8), the retained target selected again (sub_10028070), and the
// glow queued for the composite (+0x25).
void postProductionSceneGlowPass()
{
    PostProductionOwner* const o = publishedOwner();
    if (!Bt<0x24>(o))
        return;
    stateManagerPush();
    geom::lightManagerSetRenderTargetTexture(0, target<0x7A4>());     // sub_10005920
    effectSetTechniqueByName(o->effect, std::string("GlowMaterial"));
    effectBegin(o->effect);
    parameterAt<0x1CC>(o)->setFloat(F<0xC0>(o));                    // GLOWSTRENGTH
    parameterAt<0x17C>(o)->setValue(target<0x788>(), 0);             // TEXLAYER0
    effectBeginPass(o->effect, 0);
    geom::fsQuadDrawerDrawCurrentEffect();
    effectEnd(o->effect);
    stateManagerPop();
    geom::fsQuadDrawerTexturePass(0x0B, target<0x7A4>(), target<0x7A8>(), true, 0);
    geom::fsQuadDrawerTexturePass(0x0C, target<0x7A8>(), target<0x7A4>(), true, 0);
    geom::fsQuadDrawerTexturePass(0x0B, target<0x7A4>(), target<0x7A8>(), true, 0);
    geom::fsQuadDrawerTexturePass(0x0C, target<0x7A8>(), target<0x7A4>(), true, 0);
    rendererPostReselectTarget();
    Bt<0x25>(o) = 1;
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
