// The world half of Renderer::renderFrame (BF2Render.cpp): from the light frame's start to the last
// first-person queue, inside the scene bracket. Included in place in renderFrame's body, so it sees
// that function's locals (time, timeF). The Vulkan renderer flavour includes
// Code/RendVk/Scene/BF2RenderWorld.inc instead (docs/subsystems/renderer/, M2.3). Not a translation unit
// of its own.
            // PE 0x1002FE52 passes XpLightManager.cpp's coordinator at 0x10259B20, not the
            // LightManager singleton.  The old guard/frontier conflated those two objects.
            geom::prepareLightFrame(time);
            // PE 0x1002FE5F: the mode selector's first-frame step (sub_1004DF10).
            postProductionModeSelectorFrameStart(g_renderTargetSystem);

            if (geom::g_LightManager)
            {
                geom::g_LightManager->renderShadowMaps();
            }
            else
                noteOnce(64u, "LightManager (shadow-map pass + light constants)");

            // sub_100057E0(7, 0, 1.0f, 0, 0, 0) - the frame clear: RT flush + Clear ALL, black.
            flushRenderTargetsSeam();
            {
                IDirect3DDevice9* dev = static_cast<RendDX9Base*>(g_rendererBase)->device;
                dev->Clear(0, 0, 7, 0, 1.0f, 0);
            }

            if (sw(1695) && geom::g_ParticleSystemManager)
            {
                geom::particleSystemManagerBeginFrame(
                    geom::asParticleSystemManager(geom::g_ParticleSystemManager));
            }

            // sub_100383D0 - GlobalTime accumulate on the withheld constants block.
            if (g_raShaderConstants)
            {
                *reinterpret_cast<float*>(
                    raShaderConstantsAt(148)) +=
                    static_cast<float>(m_frameTime);
                g_waterClock += static_cast<float>(m_frameTime);
            }

            // The constants block is still unpublished in this
            // reconstruction, so retain its existing guard while using the exact LightManager
            // getters and destinations once it is present.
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

            // PE 0x1002FFED..0x10030006: with a terrain, its sun colour (+0x78, returned into the
            // argument slot) goes to the constants block's sun colour (sub_100387E0). The shipped
            // body tests only the terrain; the block guard follows the stores above.
            if (g_raShaderConstants && geom::g_Terrain)
            {
                Vec3 sun;
                static_cast<geom::Terrain*>(geom::g_Terrain)->getSunColorRaw(&sun);   // +0x78
                raConstantsSetSunColor(sun);                                          // sub_100387E0
            }

            // the road fade pair into the constants block (sub_10038810), and the underwater fog
            // pair (sub_100F7B00 + sub_1004FDA0) - all constants-block writers, all guarded.
            if (g_raShaderConstants && geom::g_RoadCompiledRenderer)
            {
                const float* const fade = geom::roadCompiledRendererFadeOut();   // retail +0xB0
                raShaderConstantsSetRoadFade(fade[0], fade[1]);                  // sub_10038810
            }

            // the underwater fog pair, the camera's
            // depth below the water plane into PostProductionFrameWork::updateFog, which is what
            // writes the Ra FogRange/FogColor constants and D3DRS_FOGCOLOR every frame. The
            // shipped call is unguarded (ds:0x1023F7C0 straight into ecx); the guard follows this
            // function's convention for its singletons. [CHOSEN guard]
            if (g_raShaderConstants && g_PostProductionFrameWorkOwner)
                postProductionUpdateFog(underwaterDepth());

            if (sw(1693) && m_objectDrawer)
            {
                typedef void (__thiscall* TimeFn)(void*, float);
                reinterpret_cast<TimeFn>((*reinterpret_cast<void***>(m_objectDrawer))[6])(
                    m_objectDrawer, timeF);
            }

            renderQueueFlush(0x30, 1);                       // RSMTZOnly

            // Terrain is available after the level's terrain.create command.
            IBase* terrain = geom::g_Terrain;
            if (sw(1701) && terrain)
            {
                static_cast<geom::Terrain*>(terrain)->renderWorldPassBegin();   // +0xB8
                terrain = geom::g_Terrain;
            }

            // The world pass publishes the renderer-owned accumulation
            // target and its lazily initialized projection vectors, then the current base Hemi map
            // and its four constants. The shipped guard is only byte +0x69D; the old source also
            // tested dword 477 and thereby hid a real live path. Both texture records retain their
            // retail ownership semantics inside RenderQueues.cpp.
            if (sw(1693))
            {
                // PE 0x100300A2..0x100300DD: the base texture of g_Renderer +0x774 into the
                // AccumulationMap record. PE 0x100300DD..0x100301C5: the half texel of the same
                // texture (+0x774 read again, sub_100846A0, call 0x100300F4), then the projection
                // pair, two function-local statics behind bits 0 and 1 of the guard word
                // dword_1023D948 (bit 2 is the PostProduction profiler below): the scale
                // (0.5, -0.5, 1, 1) and the offset (0.5 + half texel x, 0.5 + half texel y, 0, 0),
                // fixed by the first world pass even if the target is later recreated at another
                // size. Both are copied into the constants block on every world pass. The scale
                // has a guard bit in retail because its type has a constructor; here it is a
                // constant aggregate, and nothing can observe the difference.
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

                if (shouldToggleTransparencyAA())
                    stateManagerSetTransparencyAA(true);

                // fetch the view independently, then call +0x34.
                // Its genuine empty-path return is recovered in OverGrowth.cpp.
                if (sw(1703) && g_OverGrowth)
                {
                    IRenderView* const overGrowthView = rendererGetRenderView();
                    static_cast<geom::OverGrowth*>(g_OverGrowth)->render(overGrowthView, timeF);
                }

                if (shouldToggleTransparencyAA())
                    stateManagerSetTransparencyAA(false);

                renderQueuesFlushWorldPass();

                if (shouldToggleTransparencyAA())
                    stateManagerSetTransparencyAA(true);

                // Draw grass inside the transparency-AA bracket.
                if (sw(1702) && geom::g_UndergrowthSystem)
                    static_cast<geom::UndergrowthSystem*>(geom::g_UndergrowthSystem)->render(timeF);

                if (shouldToggleTransparencyAA())
                    stateManagerSetTransparencyAA(false);

                terrain = geom::g_Terrain;
            }

            // PE 0x100303A7..0x100303BC mirrors the pre-detail Terrain arm at +0xBC.
            if (sw(1701) && terrain)
                static_cast<geom::Terrain*>(terrain)->renderWorldPassEnd();     // +0xBC

            if (sw(1700))
                roadQueuePass();
            if (sw(1700))
            {
                if (geom::g_RoadCompiledRenderer)
                {
                    unsigned char* roadListener = static_cast<unsigned char*>(
                        geom::roadCompiledRendererListener());                   // retail +0x24
                    typedef void (__thiscall* Fn)(void*, int);
                    reinterpret_cast<Fn>((*reinterpret_cast<void***>(roadListener))[3])(
                        roadListener, 0);
                }
                if (geom::g_RoadEditableRenderer)
                {
                    // IRoadEditableRenderer +0x18 drawAll, the slot is
                    // the same in every flavour - IBase's four, then add / remove / drawAll.
                    static_cast<geom::IRoadEditableRenderer*>(geom::g_RoadEditableRenderer)->drawAll();
                }
            }

            if (sw(1714))
            {
                if (geom::g_SkyDome)
                {
                    // The SkyDome's RenderPathListener subobject (retail +0x04), slot +0x0C.
                    RenderPathListener* const skyListener =
                        static_cast<geom::SkyDome*>(geom::g_SkyDome);
                    skyListener->onRenderPathNotification(0);
                    if (sw(1715))
                    {
                        typedef void (__thiscall* SkyFn)(void*, int);
                        reinterpret_cast<SkyFn>(
                            (*reinterpret_cast<void***>(geom::g_SkyDome))[42])(
                            geom::g_SkyDome, 0);
                    }
                }
                else
                    noteOnce(128u, "SkyDome (draw pass)");
            }

            renderQueueFlush(0x3C, 1);                       // RSMTFogPass

            if (sw(1693) && isCameraUnderWater())
            {
                renderQueueFlush(0x08, -1);                  // RSMTTransparency
                renderQueueFlush(0x48, -1);                  // RSMTAux0Transparency
                renderQueueFlush(0x18, -1);                  // RSMTDeltaTransparency
                renderQueueFlush(0x58, -1);                  // RSMTAux1Transparency
            }
            if (sw(1696) && geom::g_DecalManager)
            {
                // The manager's RenderPathListener subobject (retail +0x04), slot +0x0C.
                RenderPathListener* const decalListener = static_cast<geom::DecalManager*>(
                    static_cast<geom::IDecalManager*>(geom::g_DecalManager));
                decalListener->onRenderPathNotification(0);
            }
            // PE 0x100304A5..0x100304C4: under water the additive queue is flushed here, before the
            // particles and the water; above water it waits for the transparency queues below.
            if (sw(1693) && isCameraUnderWater())
                renderQueueFlush(0x2C, 1);                   // RSMTAdditive (under water)
            if (sw(1695) && geom::g_ParticleSystemManager)
            {
                geom::asParticleSystemManager(geom::g_ParticleSystemManager)->onPathDraw(false, true);
            }
            renderQueueFlush(0x28, -1);                      // RSMTWater
            if (sw(1693))
            {
                if (!isCameraUnderWater())
                {
                    renderQueueFlush(0x08, -1);
                    renderQueueFlush(0x48, -1);
                    renderQueueFlush(0x18, -1);
                    renderQueueFlush(0x58, -1);
                }
                if (!isCameraUnderWater())
                    renderQueueFlush(0x2C, 1);               // RSMTAdditive
            }
            if (sw(1695) && geom::g_ParticleSystemManager)
            {
                geom::asParticleSystemManager(geom::g_ParticleSystemManager)->onPathDraw(false, false);
            }
            renderQueueFlush(0x40, 1);                       // RSMTFogTransparentPass
            if (m_weatherManager && sw(1695))
                geom::asWeatherManager(m_weatherManager)->render();                      // +0x1C
            if (m_rainManager && sw(1695))
                geom::asRainManager(m_rainManager)->render();                            // +0x1C
            if (sw(1714) && sw(1715) && geom::g_SkyDome)
            {
                typedef void (__thiscall* SkyFn)(void*, int);
                reinterpret_cast<SkyFn>((*reinterpret_cast<void***>(geom::g_SkyDome))[42])(
                    geom::g_SkyDome, 1);
            }
            if (sw(1717) && g_PostProductionFrameWorkOwner
                && (!m_postProductionNeedsActive || postProductionActive()))
            {
                postProductionPass();
            }

            if (m_clearDepthBeforeFirstPerson)
            {
                // sub_100057E0(2, 0, 1.0f, 0, 0, 0) - the z-only clear before the first-person
                // passes.
                flushRenderTargetsSeam();
                IDirect3DDevice9* dev = static_cast<RendDX9Base*>(g_rendererBase)->device;
                dev->Clear(0, 0, 2, 0, 1.0f, 0);
            }

            renderQueueFlush(0x0C, m_clearDepthBeforeFirstPerson);              // RSMT1Person
            renderQueueFlush(0x4C, -1);                      // RSMTAux0Person
            renderQueueFlush(0x1C, m_clearDepthBeforeFirstPerson);              // RSMTDelta1Person
            renderQueueFlush(0x5C, -1);                      // RSMTAux1Person
            // PE 0x10030658..0x10030666: the first-person particles follow Aux1Person directly;
            // Aux1PersonTransparency is flushed once, last (0x100306BE).
            if (sw(1695) && m_clearDepthBeforeFirstPerson && geom::g_ParticleSystemManager)
            {
                geom::asParticleSystemManager(geom::g_ParticleSystemManager)->onPathDraw(true, false);
            }
            renderQueueFlush(0x10, m_clearDepthBeforeFirstPerson);              // RSMT1PersonTransparency
            renderQueueFlush(0x50, -1);                      // RSMTAux0PersonTransparency
            renderQueueFlush(0x20, m_clearDepthBeforeFirstPerson);              // RSMTDelta1PersonTransparency
            renderQueueFlush(0x60, -1);                      // RSMTAux1PersonTransparency
