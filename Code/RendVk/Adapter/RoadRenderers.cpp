// rend-rewrite M5.13: the road renderers of the Vulkan build. Retail layer (README, Rules).
//
// The Vulkan flavour replaces Geom/RoadCompiledRenderer.cpp and Geom/RoadEditableRenderer.cpp with
// this unit, as M5.5 did the overgrowth's: the bodies both flavours build (the classes, their tables,
// reference counting, the queues' inserts and removals, the seams and the factories) are
// RoadCompiledRendererShared.inc and RoadEditableRendererShared.inc, included here as the retail
// units include them. What is left out is the D3D9 draw: the compiled renderer's effect and its
// parameters, its draw walk and frame constants, and the editable renderer's drawAll. The compiled
// roads are the ground overlay's (M5.7, Adapter/Roads.cpp), so:
//
// - the compiled renderer is made without its effect and keeps every field the console, the video
//   options and the seams read; it still registers its render-path listener, whose per-frame call
//   drains the queue unread, as retail's does for a disabled renderer, and the world half drains it
//   too (roadCompiledRendererDiscard), since the queue holds raw pointers into the level;
// - the editable renderer (the editor's roads) keeps its queue; nothing in the Vulkan world half
//   calls its drawAll, which logs once that it draws nothing.
#include "../../RendDX9Abi/ThunkAbi.h"
#if !defined(_MSC_VER)
#include "../../RendDX9Abi/NativeVtable.h"
#endif
#include "../../BF2/Geom/RoadCompiled.h"
#include "../../BF2/Geom/RoadCompiledTemplate.h"
#include "../../BF2/Geom/RoadEditableRenderer.h"
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/ShaderParameter.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/ModuleCommon.h"
#include "../../RendDX9Abi/PluginAbi.h"

#include "../Scene/Scene.h"

#include <cstddef>
#include <cstring>
#include <new>
#include <string>

namespace dice {
namespace hfe {
namespace geom {

extern IBase* g_RoadCompiledRenderer;
class Terrain;  // the renderer holds a pointer it never reads in this flavour

#include "../../BF2/Geom/RoadCompiledRendererShared.inc"

// Retail's constructor (PE 0x10145120) without bindEffect: the effect and its seventeen parameters
// stay null, the four retail leaves to bindEffect among them. The enabled flag and the render path
// stay as retail leaves them; the listener is registered as retail registers it.
RoadCompiledRenderer::RoadCompiledRenderer()
    : m_vptr(kPrimaryVtable)
    , m_listenerVptr(kListenerVtable)
    , m_refCount(1)
    , m_effect(0)
    , m_paramWorldViewProjection(0)
    , m_paramLocalEye(0)
    , m_paramTexBlendFactor(0)
    , m_paramFadeOut(0)
    , m_paramTexLayer3(0)
    , m_paramTexLayer4(0)
    , m_paramTexLayer2(0)
    , m_paramWorldSpaceCamPos(0)
    , m_paramScaleY(0)
    , m_paramSunColor(0)
    , m_paramGIColor(0)
    , m_paramFogRange(0)
    , m_paramFogColor(0)
    , m_paramTexProjOffset(0)
    , m_paramTexProjScale(0)
    , m_paramSinglePointColor(0)
    , m_paramAmbientIlluminationRange(0)
    , m_int84(1)
    , m_hemiDirectFlag(0)
    , m_viewDistanceScale(1.3f)
    , m_depthBias(-1.0e-05f)
    , m_slopeScaleDepthBias(-1.0e-05f)
    , m_heightmapCluster(0)
    , m_terrain(0)
{
    m_worldSpaceCamPos[0] = 0.0f;
    m_worldSpaceCamPos[1] = 0.0f;
    m_worldSpaceCamPos[2] = 0.0f;
    m_worldSpaceCamPos[3] = 0.0f;
    m_fadeOut[0] = 0.0f;
    m_fadeOut[1] = 0.0f;
    dx9rend::registerRenderPathListener(static_cast<void*>(&m_listenerVptr));   // this + 0x24
}

// Retail's destructor (PE 0x10145010) less the handles' releases: only the listener goes.
RoadCompiledRenderer::~RoadCompiledRenderer()
{
    dx9rend::unregisterRenderPathListener(static_cast<void*>(&m_listenerVptr));
}

// The listener's per-frame call: the queue is drained unread, as retail's disabled renderer drains it.
void RoadCompiledRenderer::onRenderPathNotification()
{
    m_roads.clear();
}

// The Vulkan world half (RendVk/Scene/BF2RenderWorld.inc) empties the queue after the roads' frame
// call (M2.11): it holds raw pointers into the level and would outlive its unload otherwise.
void roadCompiledRendererDiscard()
{
    if (g_RoadCompiledRenderer)
        static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))->m_roads.clear();
}

#include "../../BF2/Geom/RoadEditableRendererShared.inc"

// Retail's walk draws each queued editable road through its D3D9 draw; the Vulkan world half never
// calls it (the editor's roads are not drawn by this flavour).
void RoadEditableRenderer::drawAll()
{
    ::rendvk::scene::skip("RoadEditableRenderer::drawAll (the editor's roads)", "not planned");
}

} // namespace geom
} // namespace hfe
} // namespace dice
