// rend-rewrite M2.3, M2.8, M2.9, M2.10: the Vulkan world half of Renderer::renderFrame. Included by
// Code/BF2/RendDX9/BF2Render.cpp inside renderFrame's scene bracket in place of
// RendDX9/BF2RenderWorld.inc, so it sees that function's locals (time, timeF). Not a translation
// unit of its own.
//
// It keeps the D3D9 half's order and its CPU work - the light frame, the ObjectDrawer's queue fill
// (retail's particle frame went with its renderers, M5.13) - and draws the world into the scene (Scene/Scene.h): the scene pass
// opens with the camera of the render view and the frame's light read from the light manager
// (M2.8), the ported passes draw into it in their retail places, and the tonemap writes it into
// the swapchain. A pass that is not ported is logged once (scene::skip) and not called; the Ra
// queues the frame filled are emptied without drawing (renderQueuesDiscard). Static meshes are
// touched in the GPU scene by the ObjectDrawer's walk (GpuScene/GpuScene.h, M3.6), before the scene
// opens, since scene::begin runs the scene's culling pass (M3.9): its opaque
// bucket is drawn where retail flushes the world queues, its transparent bucket where retail
// flushes the transparency queue. The terrain draws through its
// own world pass (Terrain/TerrainWorldPass.inc, M2.9) in retail's two places: the patches in one
// pass at the first, the surrounding patches at the second. The sky dome draws after the world
// queues and the roads, in retail's place (Sky/SkyDomeDraw.inc, M2.10); the flare is handed over
// in sky pass 1's place and the glare sprites draw after the blended draws (M6.9). After the tonemap the
// back buffer's depth and stencil are cleared, as the D3D9 half's frame clear does, for the
// overlays drawn after this half.
//
// The Ra constant table is not written (M2.8): no RaShader draws in this build, and the light the
// queue's shader needs is in the scene's frame constants. Left out: the global time, the light
// colours, the terrain's sun, the road fade, the accumulation map and the base hemi map. Static
// meshes read neither the terrain's sun nor the hemi map in retail; the terrain reads its sun and GI
// colours from the terrain itself (scene::Lighting, M2.9), and the hemi-mapped renderers (M3) take
// theirs from their sources when they are ported. The fog update stays: NametagManager::calcFog
// reads its FogRange on the CPU.
//
// Its whole CPU time is the timing file's "cpu:world" item (M3.13); "cpu:object drawer" and
// "cpu:gpu scene cull" are parts of it.

            const std::chrono::steady_clock::time_point rendvkWorldStart = std::chrono::steady_clock::now();
            geom::prepareLightFrame(time);
            postProductionModeSelectorFrameStart(g_renderTargetSystem);

            // LightManager::renderShadowMaps is not called: the sun's native cascades replace retail's
            // shadow map (M6.6, Shadow/Shadow.h), drawn when the scene begins.

            // Retail's particle renderers are not built (M5.13), so their frame begin is not called;
            // the native particles' clock (M5.9) advances here, and their simulation runs when the
            // scene begins.
            ::rendvk::particle::advance(static_cast<float>(m_frameTime));
            // The water's waves (M5.11) run on the same clock.
            ::rendvk::water::advance(static_cast<float>(m_frameTime));
            // And the glare sprites' visibility (M6.9).
            ::rendvk::glare::advance(static_cast<float>(m_frameTime));

            // The water clock, which the terrain's water reads (the D3D9 half advances it with the
            // Ra table's time).
            g_waterClock += static_cast<float>(m_frameTime);
            if (g_raShaderConstants && g_PostProductionFrameWorkOwner)
                postProductionUpdateFog(underwaterDepth());

            // The deferred pass of the engine adapter, the ObjectDrawer's replacement (Adapter/Drawer.cpp,
            // M3.7): static, bundled and skinned meshes are touched in the GPU scene (M3.6, M3.11,
            // M3.12). Its CPU time is the timing file's "cpu:object drawer" item; the adapter
            // writes the per-type counts of what it walked to the timing file too.
            ::rendvk::gpuscene::beginFrame();
            if (sw(1693) && m_objectDrawer)
            {
                const ::rendvk::scene::CpuTimer walkTimer("object drawer");
                typedef void (__thiscall* TimeFn)(void*, float);
                reinterpret_cast<TimeFn>((*reinterpret_cast<void***>(m_objectDrawer))[6])(
                    m_objectDrawer, timeF);
            }

            // The scene opens after the walk, so its culling pass sees the frame's touches (M3.9). The
            // camera: IRenderView's world-to-view matrix and projection, converted to reverse-Z; the
            // light: the light manager's sky light and colours (M2.8).
            ::rendvk::gfx::CommandList* sceneCommands = 0;
            {
                IRenderView* const view = rendererGetRenderView();
                const float* const cameraMatrix = view->getViewMatrixPtr()->m;
                const float nearPlane = view->getNearPlane();
                ::rendvk::scene::View sceneView = ::rendvk::scene::makeView(
                    view->getInverseViewMatrixPtr()->m, view->getProjectionMatrixPtr()->m,
                    &cameraMatrix[12], nearPlane, nearPlane + view->getFarPlane(),
                    view->getProjectionMode() == 1);
                sceneView.zoom = view->getZoom();
                // The range is retail's far plane, the level's view distance (M6.8): the culling, the
                // ground and the water end on its sphere and the fog is full there. The projection's
                // far plane moves out to twice it, so its flat cut never falls inside the range; the
                // far plane the engine reads is unchanged.
                sceneView.range = view->getFarPlane();
                if (view->getProjectionMode() != 1)
                    sceneView = ::rendvk::scene::withFarPlane(sceneView, nearPlane + 2.0f * sceneView.range);
                // The level's fog, converted (Adapter/Fog.cpp).
                ::rendvk::retail::fogUpdate(sceneView.range);
                // The light manager's point and spot lights as native lights (M6.7), after the walk
                // so a flash finds its carriers' instances.
                ::rendvk::retail::lightsUpdate();
                // The video options' native settings (M6.12), before the scene reads them.
                ::rendvk::retail::videoOptionsUpdate();
                sceneCommands = ::rendvk::scene::begin(sceneView, ::rendvk::scene::readLighting());
            }
            if (!sceneCommands)
            {
                // No scene this frame (the window has no area, or no device): the frame clear, on the
                // screen (M6.14).
                ::rendvk::screen::clear(true, ::rendvk::gfx::Colour{0.0f, 0.0f, 0.0f, 0.0f}, true, true);
            }

            // RSMTZOnly holds only the depth of first-person bundled meshes, which retail writes into
            // the world's depth before the terrain so that the world behind them is rejected early.
            // The overlay clears depth and draws them after the world instead (M3.11), so nothing
            // needs the mask; the early rejection is not done.

            // The terrain (M2.9): the culler, then the whole terrain in one pass into the scene. Since
            // M6.11 it draws after the GPU scene's opaque bucket, so the ground behind buildings, trees
            // and plants fails the depth test instead of being shaded (its pixels cost the most).
            IBase* terrain = geom::g_Terrain;
            const bool terrainPass = sw(1701) && terrain;

            if (sw(1693))
            {
                // The trees are GPU-scene instances (M5.5, Adapter/Overgrowth.cpp): the overgrowth's
                // render hands them the drawOvergrowth switch (sw(1703)) and its view distance when
                // either changed, so it is called whatever the switch says.
                if (g_OverGrowth)
                    static_cast<geom::OverGrowth*>(g_OverGrowth)->render(rendererGetRenderView(), timeF);
                if (sceneCommands)
                    ::rendvk::gpuscene::draw(*sceneCommands, ::rendvk::gpuscene::Bucket::opaque);
            }
            if (terrainPass)
                static_cast<geom::Terrain*>(terrain)->renderWorldPassBegin();   // +0xB8

            if (sw(1693))
            {
                // The undergrowth is the scatter's (M5.6, Adapter/Undergrowth.cpp): its render hands the
                // scatter the drawUndergrowth switch (sw(1702)), its settings and the ground's inputs
                // when they changed, so it is called whatever the switch says. The scatter's plants
                // were drawn with the opaque bucket above.
                if (geom::g_UndergrowthSystem)
                    static_cast<geom::UndergrowthSystem*>(geom::g_UndergrowthSystem)->render(timeF);
                terrain = geom::g_Terrain;
            }

            // The surrounding terrain out to the horizon (M2.9).
            if (sw(1701) && terrain)
                static_cast<geom::Terrain*>(terrain)->renderWorldPassEnd();     // +0xBC
            // The heightfield's and the ground's debug views over the terrain (M4.2, M4.4).
            if (sceneCommands)
                ::rendvk::scene::drawDebugViews(*sceneCommands);

            // The roads (M5.7) draw through the ground overlay, which the ground blended in above: the
            // frame's call places the compiled roads' writers and switches the overlay with the pass's
            // switch and the renderer's drawRoads (Adapter/Roads.cpp). The compiled-road queue is
            // emptied unread: nothing else drains it, and it holds raw pointers into the level.
            ::rendvk::retail::roadsRender(sw(1700) && rendererRenderSwitch(0x6A4) != 0);
            geom::roadCompiledRendererDiscard();

            // The sky dome (M2.10) into the pixels nothing drew, then the flare's pass 0, which draws
            // nothing (SkyDome::drawFlare returns for a mode of 0 or less).
            if (sw(1714) && geom::g_SkyDome)
            {
                RenderPathListener* const skyListener = static_cast<geom::SkyDome*>(geom::g_SkyDome);
                skyListener->onRenderPathNotification(0);
                if (sw(1715))
                    static_cast<geom::SkyDome*>(geom::g_SkyDome)->drawFlare(0);
            }

            // Retail flushes RSMTFogPass here and RSMTFogTransparentPass after the blended draws. No
            // drawer of the Vulkan build fills either queue (M6.1's census), and the fog they drew is
            // the surfaces' height fog (M6.8), so neither is flushed.
            // The decals (M5.8) were applied by the surfaces they lie on, from the frame's list: here,
            // in retail's place, the decal objects take whether their owner was drawn (retail's
            // renderer cleared the flag after its draw) and the decals' clock advances; the pass's
            // switch decides whether the next frame draws them (Adapter/Decals.h).
            if (geom::g_DecalManager)
                geom::decalAdapterFrame(static_cast<float>(m_frameTime), sw(1696));
            // The particles (M5.10): the engine's systems are native instances (Adapter/Particles.h),
            // keyed into the blended sort below; retail's onPathDraw is not called.
            // The water (M5.11, Water/Water.h), where retail flushes its water queue: the sea and the water
            // statics shaded over the opaque scene with its depth read in place, then their depth stamped,
            // so the blended draws below test against the water like an opaque surface.
            if (sceneCommands)
                ::rendvk::water::draw(*sceneCommands);
            // The blended draws read the world's depth (M5.9: the particles soften against it), so the
            // scene pass continues with its depth read-only; the native particles are keyed into the
            // transparent bucket's sort.
            if (sceneCommands && ::rendvk::scene::readDepth())
                ::rendvk::gpuscene::draw(*sceneCommands, ::rendvk::gpuscene::Bucket::transparent);
            if ((m_weatherManager || m_rainManager) && sw(1695))
                ::rendvk::scene::skip("WeatherManager and RainManager::render", "not planned");
            // The glare sprites (M6.9, Glare/Glare.h): sky pass 1 hands the sun flare over as one
            // (Sky/SkyDomeFlareDraw.inc), hidden in a frame it does not; the bundled glows, retail's
            // additive queue, are others, handed over with their meshes (Mesh/BundledMeshScene.cpp).
            // They are added over the scene here, after the blended draws; retail's pass 2, which
            // drew the flare after this half, does nothing.
            ::rendvk::retail::flareFrame();
            if (sw(1714) && sw(1715) && geom::g_SkyDome)
                static_cast<geom::SkyDome*>(geom::g_SkyDome)->drawFlare(1);
            if (sceneCommands)
                ::rendvk::glare::draw(*sceneCommands);
            // Retail's glow pass: the Vulkan flavour's (Adapter/PostProduction.cpp) logs that the
            // expansion's glow is not drawn (M6.10).
            if (sw(1717) && g_PostProductionFrameWorkOwner
                && (!m_postProductionNeedsActive || postProductionActive()))
                postProductionPass();

            // The first-person queues (M3.11): the GPU scene's overlay bucket, over a cleared depth, as
            // retail clears it (m_clearDepthBeforeFirstPerson, 1 unless the console row turns it off).
            // Its own-view instances draw with the second render view's projection, as retail draws
            // a mesh with an FOV override; the view shares the main view's matrix.
            if (sceneCommands)
            {
                IRenderView* const firstPerson = getRenderView2();
                ::rendvk::scene::FrameRef overlayFrame = ::rendvk::scene::frame();
                bool overlayOpen = true;
                if (firstPerson)
                {
                    const float* const cameraMatrix = firstPerson->getViewMatrixPtr()->m;
                    const float nearPlane = firstPerson->getNearPlane();
                    const ::rendvk::scene::View overlayView = ::rendvk::scene::makeView(
                        firstPerson->getInverseViewMatrixPtr()->m, firstPerson->getProjectionMatrixPtr()->m,
                        &cameraMatrix[12], nearPlane, nearPlane + firstPerson->getFarPlane(),
                        firstPerson->getProjectionMode() == 1);
                    if (m_clearDepthBeforeFirstPerson)
                        overlayOpen = ::rendvk::scene::overlay(overlayView, overlayFrame);
                    else
                        ::rendvk::scene::skip("first person without the depth clear (renderer.clearDepthBeforeFirstPerson 0)",
                                              "not planned");
                }
                if (overlayOpen)
                    ::rendvk::gpuscene::draw(*sceneCommands, ::rendvk::gpuscene::Bucket::overlay, &overlayFrame);
            }
            // First-person particles are native instances in the overlay layer, drawn with the overlay
            // bucket above (M5.10).
            renderQueuesDiscard();
            ::rendvk::gpuscene::endFrame();
            ::rendvk::scatter::endFrame();
            ::rendvk::particle::endFrame();
            ::rendvk::water::endFrame();
            ::rendvk::overlay::endFrame();

            if (sceneCommands)
            {
                // Post-production's TV and tinnitus, handed to the native screen effects under
                // retail's condition for its composite (M6.10), which scene::end draws.
                if (sw(1717) && g_PostProductionFrameWorkOwner
                    && (!m_postProductionNeedsActive || postProductionActive()))
                    ::rendvk::retail::postProductionFrame();
                ::rendvk::scene::end();
                // The back buffer's depth and stencil for the overlays, on the screen (M6.14); the colour
                // is the scene's.
                ::rendvk::screen::clear(false, ::rendvk::gfx::Colour{0.0f, 0.0f, 0.0f, 0.0f}, true, true);
            }
            ::rendvk::scene::addCpuTime("world", std::chrono::duration<double, std::milli>(
                                                     std::chrono::steady_clock::now() - rendvkWorldStart).count());
