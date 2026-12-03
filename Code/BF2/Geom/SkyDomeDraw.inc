// SkyDome::onRenderPathNotification, the dome and cloud draw. Included by SkyDome.cpp in place;
// not a translation unit of its own. The Vulkan flavour includes Code/RendVk/Sky/SkyDomeDraw.inc
// instead (docs/subsystems/renderer/, M2.10).

#pragma warning(push)
// C4700/C4701 are correct here and are silenced only because the defect they report is the shipped
// behaviour this body exists to reproduce. See the waterLevel note inside.
#pragma warning(disable : 4700 4701)

// PE 0x101392A0: draws the dome and clouds using the camera rotation and a temporary far plane of
// 2500. Dome scaling also scales its translation before projection.
void SkyDome::onRenderPathNotification(int unused)
{
    (void)unused;

    if (!m_skyTemplatePtr)
        return;

    // The "SkyDome" profiler (object at PE 0x1025D168, guard bit 0 of PE 0x1025D3D0) registers on
    // first use after the null test above and is closed on the single exit below.
    static dx9rend::QueueProfiler profiler(std::string("SkyDome"));
    profiler.begin();

    m_paramLightingBlend->setFloat(m_lightingBlend);
    m_paramLightingColor->setValue(&m_lightingColor, 0);

    // the fog colour, xyz from the RaShaderConstants block, w forced to 1.
    // (The shipped body also spills the blue channel into an adjacent stack slot that is later
    // reused for the scale vector; a dead store, not reproduced.)
    Vec4 fogColor = { 0.0f, 0.0f, 0.0f, 0.0f };
    const Vec3* const fog = raShaderConstantsFogColor();
    fogColor.x = fog->x;
    fogColor.y = fog->y;
    fogColor.z = fog->z;
    fogColor.w = 1.0f;
    m_paramFogColor->setValue(&fogColor, 0);

    // waterLevel remains uninitialized when no heightmap cluster exists.
    float waterLevel;
    world::IHeightmapCluster* const cluster = heightmapCluster();
    if (cluster)
        waterLevel = cluster->getSeaWaterLevel();

    dx9rend::IRenderView* const view = dx9rend::rendererGetRenderView();
    const Mat4* const viewMatrix = view->getViewMatrixPtr();
    const Vec3* const cameraPosition = reinterpret_cast<const Vec3*>(&viewMatrix->m[12]);

    if (cameraPosition->y < waterLevel)
    {
        dx9rend::effectSetTechniqueByName(m_effect, std::string("SkyDomeUnderWater"));
    }
    else if (getHasCloudLayer() && getHasCloudLayer2() && m_cloudLayerCount > 1)
    {
        dx9rend::effectSetTechniqueByName(m_effect, std::string("SkyDomeNV3xDualClouds"));
    }
    else if (getHasCloudLayer() && m_cloudLayerCount)
    {
        if (m_lightingBlend > 0.0f)
            dx9rend::effectSetTechniqueByName(m_effect, std::string("SkyDomeNV3xLit"));
        else
            dx9rend::effectSetTechniqueByName(m_effect, std::string("SkyDomeNV3x"));
    }
    else
    {
        if (m_lightingBlend > 0.0f)
            dx9rend::effectSetTechniqueByName(m_effect, std::string("SkyDomeNV3xNoCloudsLit"));
        else
            dx9rend::effectSetTechniqueByName(m_effect, std::string("SkyDomeNV3xNoClouds"));
    }

    // guard bit 2 zeroes the scratch block that is never read. See the declaration.
    if ((g_domeOnceFlags & 2) == 0)
    {
        g_domeOnceFlags |= 2u;
        g_domeScratchUnused.x = 0.0f;
        g_domeScratchUnused.y = 0.0f;
        g_domeScratchUnused.z = 0.0f;
        g_domeScratchUnused.w = 0.0f;
    }

    // a second render-view fetch; the shipped body does not reuse the one above.
    dx9rend::IRenderView* const drawView = dx9rend::rendererGetRenderView();

    Mat4 world = Mat4::getIdentity();
    setRotateYDeg(world, m_domeRotation);
    world.m[12] += m_position.x;
    world.m[13] += m_position.y;
    world.m[14] += m_position.z;

    Vec3 scale;
    scale.x = m_domeScale;
    scale.y = m_domeScale;
    scale.z = m_domeScale;
    rendmath::scaleColumns(world, scale);

    const Mat4 inverseView = *drawView->getInverseViewMatrixPtr();
    const Mat4 worldBeforeRotate = world;
    rendmath::rotMult(world, worldBeforeRotate, inverseView);   // PE 0x10078180

    const float savedFarPlane = drawView->getFarPlane();
    drawView->setFarPlane(kSkyFarPlane);
    const Mat4* const linearProjection = drawView->getLinearProjectionMatrixPtr();
    const Mat4 worldBeforeProject = world;

    // Full multiplication preserves the projection's perspective column.
    world.fullMult(worldBeforeProject, *linearProjection);
    drawView->setFarPlane(savedFarPlane);

    world.m[15] = 1.0f;
    m_paramWorldViewProjection->setValue(&world, 0);

    dx9rend::stateManagerPush();
    dx9rend::effectBegin(m_effect);

    m_paramTexLayer0->setValue(m_skyTextureTex, 0);
    dx9rend::vertexDeclarationBind(m_vertexDeclClouds);

    StaticMeshTemplate* const skyTemplate = asStaticMesh(m_skyTemplatePtr);
    dx9rend::vertexBufferBindStream(skyTemplate->m_vertexStream, 0);
    dx9rend::vertexBufferBindStream(skyTemplate->m_uvStreams[0], 1);

    if (m_hasCloudLayer && m_cloudLayerCount)
    {
        m_paramTexLayer1->setValue(m_cloudTextureTex, 0);

        if ((g_domeOnceFlags & 4) == 0)
        {
            g_domeOnceFlags |= 4u;
            g_texOffsetConstant.x = 0.0f;
            g_texOffsetConstant.y = 0.0f;
            g_texOffsetConstant.z = 0.0f;
            g_texOffsetConstant.w = 0.0f;
        }
        g_texOffsetConstant.x = m_texOffset.x;
        g_texOffsetConstant.y = m_texOffset.y;
        m_paramTexOffset->setValue(&g_texOffsetConstant, 0);

        if (m_hasCloudLayer2 && m_cloudLayerCount > 1)
        {
            m_paramTexLayer2->setValue(m_cloudTexture2Tex, 0);

            if ((g_domeOnceFlags & 8) == 0)
            {
                g_domeOnceFlags |= 8u;
                g_texOffset2Constant.x = 0.0f;
                g_texOffset2Constant.y = 0.0f;
                g_texOffset2Constant.z = 0.0f;
                g_texOffset2Constant.w = 0.0f;
            }
            g_texOffset2Constant.x = m_texOffset2.x;
            g_texOffset2Constant.y = m_texOffset2.y;
            m_paramTexOffset2->setValue(&g_texOffset2Constant, 0);

            if ((g_domeOnceFlags & 0x10) == 0)
            {
                g_domeOnceFlags |= 0x10u;
                g_cloudLerpConstant.x = 0.0f;
                g_cloudLerpConstant.y = 0.0f;
                g_cloudLerpConstant.z = 0.0f;
                g_cloudLerpConstant.w = 0.0f;
            }
            g_cloudLerpConstant.x = m_cloudLerpFactors.x;
            g_cloudLerpConstant.y = m_cloudLerpFactors.y;
            m_paramCloudLerpFactors->setValue(&g_cloudLerpConstant, 0);
        }

        if ((g_domeOnceFlags & 0x20) == 0)
        {
            g_domeOnceFlags |= 0x20u;
            g_cloudsFadeOutConstant.x = 0.0f;
            g_cloudsFadeOutConstant.y = 0.0f;
            g_cloudsFadeOutConstant.z = 0.0f;
            g_cloudsFadeOutConstant.w = 0.0f;
        }
        // x = the near fade distance, y = the span, not the far distance.
        g_cloudsFadeOutConstant.x = m_fadeCloudsDistances.x;
        g_cloudsFadeOutConstant.y = m_fadeCloudsDistances.y - m_fadeCloudsDistances.x;
        m_paramCloudsFadeOutDist->setValue(&g_cloudsFadeOutConstant, 0);
    }

    dx9rend::indexBufferBind(skyTemplate->m_indexBuffer);
    dx9rend::effectBeginPass(m_effect, 0);
    submitIndexedGeometry(skyTemplate, m_skyMaterial);
    dx9rend::effectEnd(m_effect);
    dx9rend::stateManagerPop();

    dx9rend::QueueProfiler::end();
}

#pragma warning(pop)
