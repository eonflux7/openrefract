// rend-rewrite M2.3: the Vulkan world half of Renderer::renderFrame. Included by
// Code/BF2/RendDX9/BF2Render.cpp inside renderFrame's scene bracket in place of
// RendDX9/BF2RenderWorld.inc, so it sees that function's locals (time, timeF). Not a translation
// unit of its own.
//
// It keeps the D3D9 half's order and its CPU work - the light frame, the particle frame, the
// ObjectDrawer's queue fill, the light and hemi-map constants - and draws the world into the scene
// (Scene/Scene.h): the scene pass opens with the camera of the render view, the ported passes draw
// into it in their retail places, and the tonemap writes it into the swapchain. A pass that is not
// ported is logged once (scene::skip) and not called; the Ra queues the frame filled are emptied
// without drawing (renderQueuesDiscard). Static meshes fill our queue (Queue/Queue.h, M2.7): its
// opaque bucket is drawn where retail flushes the world queues, its transparent bucket where
// retail flushes the transparency queue. After the tonemap the back buffer's depth and stencil are
// cleared, as the D3D9 half's frame clear does, for the overlays drawn after this half.

            geom::prepareLightFrame(time);
            postProductionModeSelectorFrameStart(g_renderTargetSystem);

            ::rendvk::scene::skip("LightManager::renderShadowMaps", "M4");

            // The camera: IRenderView's world-to-view matrix and projection, converted to reverse-Z.
            ::rendvk::gfx::CommandList* sceneCommands = 0;
            {
                IRenderView* const view = rendererGetRenderView();
                const float* const cameraMatrix = view->getViewMatrixPtr()->m;
                const float nearPlane = view->getNearPlane();
                const ::rendvk::scene::View sceneView = ::rendvk::scene::makeView(
                    view->getInverseViewMatrixPtr()->m, view->getProjectionMatrixPtr()->m,
                    &cameraMatrix[12], nearPlane, nearPlane + view->getFarPlane(),
                    view->getProjectionMode() == 1);
                sceneCommands = ::rendvk::scene::begin(sceneView);
            }
            if (!sceneCommands)
            {
                // No scene this frame (the window has no area, or no device): the D3D9 frame clear.
                flushRenderTargetsSeam();
                IDirect3DDevice9* dev = static_cast<RendDX9Base*>(g_rendererBase)->device;
                dev->Clear(0, 0, 7, 0, 1.0f, 0);
            }

            if (sw(1695) && geom::g_ParticleSystemManager)
            {
                geom::particleSystemManagerBeginFrame(
                    geom::asParticleSystemManager(geom::g_ParticleSystemManager));
            }

            // The Ra constants block, as the D3D9 half writes it (M2.8 moves the light colours into
            // the scene's frame constants).
            if (g_raShaderConstants)
            {
                *reinterpret_cast<float*>(raShaderConstantsAt(148)) += static_cast<float>(m_frameTime);
                g_waterClock += static_cast<float>(m_frameTime);
            }
            if (g_raShaderConstants && geom::g_LightManager)
            {
                geom::LightManager* const lights = geom::g_LightManager;
                const Vec3& staticSky = lights->getStaticSkyColor();
                *reinterpret_cast<Vec3*>(raShaderConstantsAt(0x1F8)) = staticSky;

                const Vec3& treeSky = lights->getTreeSkyColor();
                Vec3& treeSkyConstant = *reinterpret_cast<Vec3*>(raShaderConstantsAt(0x154));
                treeSkyConstant.x = treeSky.x * 0.5f;
                treeSkyConstant.y = treeSky.y * 0.5f;
                treeSkyConstant.z = treeSky.z * 0.5f;

                *reinterpret_cast<Vec3*>(raShaderConstantsAt(0x214)) =
                    lights->getStaticSpecularColor();
                *reinterpret_cast<Vec3*>(raShaderConstantsAt(0x230)) =
                    lights->getSinglePointColor();
                *reinterpret_cast<Vec3*>(raShaderConstantsAt(0x24C)) =
                    lights->getDynamicPointColor();
                *reinterpret_cast<unsigned int*>(raShaderConstantsAt(0x25C)) =
                    isExpansionPack() ? 1u : 0u;
                *reinterpret_cast<float*>(raShaderConstantsAt(0x264)) =
                    lights->getOccludedSkyNightIntensity();
            }
            if (g_raShaderConstants && geom::g_Terrain)
            {
                Vec3 sun;
                static_cast<geom::Terrain*>(geom::g_Terrain)->getSunColorRaw(&sun);   // +0x78
                raConstantsSetSunColor(sun);
            }
            if (g_raShaderConstants && geom::g_RoadCompiledRenderer)
            {
                const float* const fade = geom::roadCompiledRendererFadeOut();
                raShaderConstantsSetRoadFade(fade[0], fade[1]);
            }
            if (g_raShaderConstants && g_PostProductionFrameWorkOwner)
                postProductionUpdateFog(underwaterDepth());

            // The ObjectDrawer fills the queues: static meshes our queue (M2.7), bundled and skinned
            // meshes the Ra queues. Its CPU time is the timing file's "cpu:object drawer" item.
            ::rendvk::queue::beginFrame();
            if (sw(1693) && m_objectDrawer)
            {
                const ::rendvk::queue::WalkTimer walkTimer("object drawer");
                typedef void (__thiscall* TimeFn)(void*, float);
                reinterpret_cast<TimeFn>((*reinterpret_cast<void***>(m_objectDrawer))[6])(
                    m_objectDrawer, timeF);
            }

            ::rendvk::scene::skip("queue RSMTZOnly (bundled-mesh depth)", "M3");

            IBase* terrain = geom::g_Terrain;
            if (sw(1701) && terrain)
                ::rendvk::scene::skip("Terrain::renderWorldPassBegin (light target, drawMain)", "M2.9");

            if (sw(1693))
            {
                // The accumulation map and the base hemi map, as the D3D9 half publishes them.
                raShaderConstantsSetAccumulationMap(
                    static_cast<Renderer*>(g_Renderer)->getHemiScratchTexture());
                const Math::Vec2 halfTexel = geom::textureHalfTexelSize(
                    static_cast<Renderer*>(g_Renderer)->getHemiScratchTexture());
                static const Vec4 accumulationScale = { 0.5f, -0.5f, 1.0f, 1.0f };
                static const Vec4 accumulationOffset =
                    { halfTexel.x + 0.5f, halfTexel.y + 0.5f, 0.0f, 0.0f };
                raShaderConstantsSetAccumulationProjection(&accumulationScale.x,
                                                           &accumulationOffset.x);

                geom::HemiMap* const hemiMap = geom::g_HemiMapManager->getBaseHemiMap();
                if (hemiMap)
                {
                    raShaderConstantsSetHemiMapTexture(hemiMap->texture);
                    const geom::HemiMapInfo& info =
                        geom::g_HemiMapManager->getHemiMapInfo(hemiMap);
                    raShaderConstantsSetHemiMapInfo(&info.positionX);
                }

                if (sw(1703) && g_OverGrowth)
                    ::rendvk::scene::skip("OverGrowth::render", "M3");
                if (sceneCommands)
                    ::rendvk::queue::flush(*sceneCommands, ::rendvk::queue::Bucket::opaque);
                ::rendvk::scene::skip("renderQueuesFlushWorldPass (bundled and skinned meshes)", "M3");
                if (sw(1702) && geom::g_UndergrowthSystem)
                    ::rendvk::scene::skip("UndergrowthSystem::render", "M3");
                terrain = geom::g_Terrain;
            }

            if (sw(1701) && terrain)
                ::rendvk::scene::skip("Terrain::renderWorldPassEnd (drawFinal, surrounding terrain)", "M2.9");

            if (sw(1700))
                ::rendvk::scene::skip("roads (roadQueuePass, RoadCompiledRenderer, RoadEditableRenderer)",
                                      "M3");

            if (sw(1714) && geom::g_SkyDome)
                ::rendvk::scene::skip("SkyDome (dome pass 0)", "M2.10");

            ::rendvk::scene::skip("queue RSMTFogPass", "M3");
            if (sw(1696) && geom::g_DecalManager)
                ::rendvk::scene::skip("DecalManager (render path)", "M3");
            if (sw(1695) && geom::g_ParticleSystemManager)
                ::rendvk::scene::skip("ParticleSystemManager::onPathDraw", "M3");
            ::rendvk::scene::skip("queue RSMTWater", "M3");
            if (sceneCommands)
                ::rendvk::queue::flush(*sceneCommands, ::rendvk::queue::Bucket::transparent);
            ::rendvk::scene::skip("queues transparency (bundled and skinned meshes), additive", "M3");
            ::rendvk::scene::skip("queue RSMTFogTransparentPass", "M3");
            if ((m_weatherManager || m_rainManager) && sw(1695))
                ::rendvk::scene::skip("WeatherManager and RainManager::render", "M3");
            if (sw(1714) && sw(1715) && geom::g_SkyDome)
                ::rendvk::scene::skip("SkyDome pass 1 (sun flare)", "M4");
            if (sw(1717) && g_PostProductionFrameWorkOwner
                && (!m_postProductionNeedsActive || postProductionActive()))
                ::rendvk::scene::skip("postProductionPass", "M4");

            ::rendvk::scene::skip("first-person queues", "M3");
            renderQueuesDiscard();
            ::rendvk::queue::endFrame();

            if (sceneCommands)
            {
                ::rendvk::scene::end();
                // The back buffer's depth and stencil for the overlays; the colour is the scene's.
                flushRenderTargetsSeam();
                IDirect3DDevice9* dev = static_cast<RendDX9Base*>(g_rendererBase)->device;
                dev->Clear(0, 0, 6, 0, 1.0f, 0);
            }
