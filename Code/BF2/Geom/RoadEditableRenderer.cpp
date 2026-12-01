// Draws editable roads from a copied queue; the queue is normally empty in the game.


#ifdef BF2_IMAGE_RENDDX9

#include "RoadEditableRenderer.h"
#include "RoadTemplate.h"                 // IRoadTemplate::getPriority (+0x4C)
#include "XpLightManager.h"               // lightManagerSetRenderTargetTexture (sub_10005920)

#include "../RendDX9/RendDX9Base.h"       // rendererGetHemiScratchTexture, stateManagerClear
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/ModuleCommon.h"

#include <new>

namespace dice {
namespace hfe {
namespace geom {

// The bodies the Vulkan flavour shares (rend-rewrite M5.13).
#include "RoadEditableRendererShared.inc"

namespace {

// drawAll's "no priority seen yet" sentinel for both minima.
const int kNoPriority = 999999999;

} // anonymous namespace

// Draws a copy of the road queue by template priority, then road priority within a template.
// Changes to the original queue during draw do not affect this pass. Clears the coverage
// mask before drawing. At least one remaining template priority must be below 999999999;
// otherwise winner selection leaves a null pointer. Priority calls remain repeated.
// PE 0x10144520
void RoadEditableRenderer::drawAll()
{
    RoadEditableList queue(m_roads);
    if (!queue.empty())
    {
        lightManagerSetRenderTargetTexture(0, dx9rend::rendererGetHemiScratchTexture());
        dx9rend::stateManagerClear(1u, 0x00FFFFFFu, 0.0f, 0u);
        lightManagerSetRenderTargetTexture(0, 0);
        do
        {
            // No winner leaves `best` singular and the draw below dereferences it, as shipped
            // (retail: a null node).
            RoadEditableList::iterator best = RoadEditableList::iterator();
            IRoadTemplate* bestTemplate = 0;
            int lowestTemplatePriority = kNoPriority;
            int lowestRoadPriority = kNoPriority;
            for (RoadEditableList::iterator node = queue.begin(); node != queue.end(); ++node)
            {
                IRoadEditable* const road = *node;
                IRoadTemplate* const roadTemplate = road->getTemplate();         // +0x20
                if (roadTemplate->getPriority() < lowestTemplatePriority)         // +0x4C
                {
                    lowestRoadPriority = road->getPriority();                     // +0x40
                    lowestTemplatePriority = roadTemplate->getPriority();
                    bestTemplate = roadTemplate;
                    best = node;
                }
                else if (roadTemplate == bestTemplate &&
                         road->getPriority() < lowestRoadPriority)
                {
                    lowestRoadPriority = road->getPriority();
                    best = node;
                }
            }
            (*best)->draw();                                                      // +0x10
            queue.erase(best);
        }
        while (!queue.empty());
    }
}

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
