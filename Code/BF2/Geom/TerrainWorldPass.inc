// Terrain::update and the two arms Renderer::renderFrame calls, Terrain::renderWorldPassBegin and
// Terrain::renderWorldPassEnd: the terrain's draw half. Included by TerrainDraw.cpp in place; not a
// translation unit of its own. The Vulkan flavour includes Code/RendVk/Terrain/TerrainWorldPass.inc
// instead (docs/rend-rewrite/, M2.9).

// The two arms Renderer::renderFrame calls, and update (slot +0x28).

// the culler's per-frame step, then the water constants.
void Terrain::update()
{
    m_culler->update();
    updateWaterConstants();                                               // vslot +0xE0
}

// Draws the main terrain and water before world objects (PE 0x100E0E50).
void Terrain::renderWorldPassBegin()
{
    dx9rend::stateManagerPush();
    update();                                                             // vslot +0x28
    applyFrameConstants();
    if (m_drawMain)
        drawMain();
    if (m_flag35A)
        drawWater();                                                      // vslot +0xD8
    dx9rend::stateManagerPop();
}

// Draws the terrain colour passes and surrounding ring after world objects (PE 0x100E10C0).
void Terrain::renderWorldPassEnd()
{
    dx9rend::stateManagerPush();
    if (m_drawMain)
        drawFinal();
    if (m_flag359 && m_surroundingBuilt)
        drawSurrounding();
    dx9rend::stateManagerPop();
}
