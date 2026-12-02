// rend-rewrite M6.10: post-production of the Vulkan build. Retail layer (README, Rules).
//
// The Vulkan flavour replaces RendDX9/PostProductionFrameWork.cpp with this unit, as M5.13 did the
// road renderers': the bodies both flavours build (the owner, its three tables, the tinnitus
// listener, the mode selector and its presets, the fog record and the console accessors) are
// PostProductionFrameWorkShared.inc, included here as the retail unit includes it. What is left out
// is the D3D9 draw, so:
//
// - the owner is made without the PostProduction effect, its parameter handles and the helper
//   textures, which stay null; everything the engine, the console and the fog read is kept;
// - postProductionFrame (Adapter/PostProduction.h) hands the TV and the tinnitus to the native screen
//   effects each frame (Post/Post.h), with a new look rather than retail's: the TV becomes the camera
//   feed, the tinnitus the concussion, its strength following the tinnitus record's attack, hold and
//   release in seconds (retail faded its frame-history blend linearly over the whole duration,
//   counted in frames at 30 a second). The tinnitus ends here as retail's draw ended it: state 2;
// - the expansion's modes (night vision, its gradient, the flashbang, the gas mask, the distortion),
//   the noise-texture overlay and the glow, none of which vanilla reaches, are logged once and not
//   drawn (README decisions, 2026-12-01, Post-production).
#if !defined(_MSC_VER)
#include "../../BF2/RendMisc/NativePostProductionSlots.h"
#include "../../RendDX9Abi/NativeVtable.h"
#include "../../BF2/Game/IEventListener.h"
#endif

#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/ModuleCommon.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/PluginEntry.h"   // classManager, for the mode selector's HudManager
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/Texture.h"
#include "../../BF2/RendDX9/PostProductionFrameWork.h"
#include "../../BF2/RendDX9/ShaderParameter.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/Core/EventManager.h"
#include "../../BF2/Menu/BF2HudManager.h"
#include "../../BF2/Menu/HudVehicleInformation.h"
#if !defined(_M_IX86)
#include "../../BF2/Platform/X87Compat.h"
#endif

#include "../Post/Post.h"
#include "PostProduction.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <new>
#include <stddef.h>
#include <string.h>
#include <string>

#if defined(_MSC_VER)
extern "C" int __cdecl _purecall();
#else
extern "C" void __cxa_pure_virtual();
#endif

namespace dice {
namespace hfe {
namespace dx9rend {

// Defined in BF2Render.cpp and RenderQueues.cpp, as the retail unit declares them.
extern IBase* g_PostProductionFrameWorkOwner;
extern IBase* g_Renderer;
extern void* g_renderTargetSystem;
void postProductionFrameWorkOwnerDetach(void* owner);

#include "../../BF2/RendDX9/PostProductionFrameWorkShared.inc"

namespace {

// The Vulkan flavour has no PostProduction effect and no helper textures: the owner keeps them null,
// and its detach has nothing to release.
void ownerAcquireEffect(PostProductionOwner*) {}
void ownerAcquireHelperTextures(PostProductionOwner*) {}
void ownerReleaseDrawResources(PostProductionOwner*) {}

void logOnce(bool& logged, const char* what)
{
    if (logged)
        return;
    logged = true;
    std::fprintf(stderr, "[rend-vk] post-production: %s (logged once)\n", what);
    std::fflush(stderr);
}

double now()
{
    static const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// The tinnitus as the concussion: its strength over the record's attack, hold and release.
struct Concussion
{
    bool running = false;
    unsigned int armedEnd = 0;  // the owner's end frame (+0x1C) when it was last armed
    double start = 0.0;          // when the attack began, shifted so a re-arm continues from `level`
    float level = 0.0f;
};
Concussion g_concussion;

float smooth(float x)
{
    x = std::min(std::max(x, 0.0f), 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// Advances the tinnitus one frame and returns the concussion's strength.
float tinnitusFrame(PostProductionOwner* o)
{
    Concussion& c = g_concussion;
    TinnitusRecord& t = o->tinnitus;
    if (t.state != 1)
    {
        c.running = false;
        c.level = 0.0f;
        return 0.0f;
    }
    // Retail's frame count (+0x10), which a re-arm adds the duration to (the listener, +0x1C): a new
    // end frame is a new explosion.
    ++U<0x10>(o);
    const float attack = std::max(t.attack, 0.0f);
    const float hold = std::max(t.hold, 0.0f);
    const float release = std::max(t.release, 0.01f);
    if (!c.running || U<0x1C>(o) != c.armedEnd)
    {
        // From the current level: the attack is only as long as what is left of it.
        c.start = now() - static_cast<double>(attack * c.level);
        c.armedEnd = U<0x1C>(o);
        c.running = true;
        std::fprintf(stderr, "[rend-vk] post-production: tinnitus armed (attack %.2f s, hold %.2f s, "
                     "release %.2f s)\n", attack, hold, release);
        std::fflush(stderr);
    }
    const float age = static_cast<float>(now() - c.start);
    float level;
    if (age < attack)
        level = smooth(age / attack);
    else if (age < attack + hold)
        level = 1.0f;
    else
        level = 1.0f - smooth((age - attack - hold) / release);
    // Ended as retail's draw ended it: state 2, after which the active test turns off.
    if (age >= attack + hold + release || Bt<0xFA>(o))
    {
        t.state = 2;
        c.running = false;
        level = 0.0f;
        std::fprintf(stderr, "[rend-vk] post-production: tinnitus over\n");
        std::fflush(stderr);
    }
    c.level = level;
    return level;
}

// The TV as the camera feed. The TV's distortion frequency (+0xB0) counts bands in retail's texture
// space, 3.5 (the granularity's default) times the screen's height in clip space: twice that many
// over the screen; its roll (+0xAC) the band's swing, read here as a speed.
void tvFrame(PostProductionOwner* o)
{
    if (!Bt<0x27>(o))
        return;
    if (gradientTexture(o))
    {
        static bool logged = false;
        logOnce(logged, "the TV's gradient (the expansion's night vision) is not drawn");
        return;
    }
    ::rendvk::post::Feed feed;
    feed.strength = 1.0f;
    feed.tint[0] = F<0xC4>(o);
    feed.tint[1] = F<0xC8>(o);
    feed.tint[2] = F<0xCC>(o);
    feed.noise = std::min(std::max(F<0xA8>(o) * 2.0f, 0.0f), 1.0f);  // INTERFERENCE
    feed.roll = F<0xAC>(o);                                          // DISTORTIONROLL
    feed.bands = 7.0f * F<0xB0>(o);                                   // DISTORTIONFREQ
    feed.tear = F<0xB4>(o);                                           // DISTORTIONSCALE
    feed.floor = F<0xBC>(o);                                          // TVAMBIENT
    ::rendvk::post::setFeed(feed);
}

// The modes vanilla does not reach: logged once each, not drawn.
void refuseUnreached(PostProductionOwner* o)
{
    static bool flashbang = false, gasMask = false, distortion = false, noise = false;
    if (Bt<0xFA>(o))
        logOnce(flashbang, "the flashbang (the expansion's) is not drawn");
    if (F<0xE0>(o) > 0.0f)
        logOnce(gasMask, "the gas mask (the expansion's) is not drawn");
    if (Bt<0xD4>(o))
        logOnce(distortion, "the distortion (the expansion's night vision) is not drawn");
    if (o->noiseTexture)
        logOnce(noise, "the noise-texture overlay is not drawn");
}

} // anonymous namespace

// Retail's prepare also redirected the scene into its target; the native scene has its own.
void postProductionPrepare()
{
    PostProductionOwner* const o = publishedOwner();
    Bt<0xF8>(o) = 0;
    Bt<0x25>(o) = 0;
}

// The glow's passes: their queue is filled only by the expansion's glowing statics.
void postProductionPass()
{
    if (Bt<0x24>(publishedOwner()))
    {
        static bool logged = false;
        logOnce(logged, "the glow pass (the expansion's glowing statics) is not drawn");
    }
}

void postProductionSceneGlowPass()
{
    postProductionPass();
}

// Retail's composite after the first-person queues. The native effects were handed over before the
// scene ended (postProductionFrame), and the scene is already in the swapchain.
void postProductionFinish()
{
}

// Hands this frame's TV and tinnitus over, as postProductionFrame documents.
void postProductionHandOver()
{
    PostProductionOwner* const o = publishedOwner();
    if (!o)
        return;
    ::rendvk::post::setConcussion(tinnitusFrame(o));
    tvFrame(o);
    refuseUnreached(o);
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice

namespace rendvk {
namespace retail {

void postProductionFrame()
{
    ::dice::hfe::dx9rend::postProductionHandOver();
}

} // namespace retail
} // namespace rendvk
