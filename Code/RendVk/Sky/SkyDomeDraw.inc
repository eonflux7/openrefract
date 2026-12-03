// rend-rewrite M2.10: the Vulkan SkyDome::onRenderPathNotification. Included by
// Code/BF2/Geom/SkyDome.cpp in place of Geom/SkyDomeDraw.inc; not a translation unit of its own.
//
// The D3D9 body's choices and placement, drawn into the scene (Sky/Sky.h): the technique it selects
// becomes the sky shader's mode, its world matrix before the projection (the dome's rotation,
// scale and position, then the camera's rotation) is handed over and projected with the scene's
// projection on the far plane, and its parameters (the cloud offsets, lerp factors and fade
// distances, the lighting blend and colour, the fog colour) go into the shader's record. The
// geometry is the sky template's pool geometry (M2.6), drawn from index 0 with the material's
// primitive count, as the D3D9 body draws it. No effect, state manager or D3D9 resource takes part,
// so the profiler, the technique selection and the temporary far plane of 2500 are left out.
// Differences from the D3D9 body: without a heightmap cluster the camera is taken as above water
// (the D3D9 body compares against an uninitialised water level), and a primitive type other than a
// triangle list or strip is logged and not drawn. Design: docs/subsystems/renderer/ (M2.10).

void SkyDome::onRenderPathNotification(int unused)
{
    (void)unused;

    if (!m_skyTemplatePtr)
        return;
    ::rendvk::gfx::CommandList* const cmd = ::rendvk::scene::commands();
    if (!cmd)
        return;

    namespace vks = ::rendvk::sky;
    vks::Frame frame;

    // The technique, as the D3D9 body selects it.
    bool underWater = false;
    if (world::IHeightmapCluster* const cluster = heightmapCluster())
    {
        const float waterLevel = cluster->getSeaWaterLevel();
        const Mat4* const viewMatrix = dx9rend::rendererGetRenderView()->getViewMatrixPtr();
        underWater = viewMatrix->m[13] < waterLevel;
    }
    if (underWater)
    {
        frame.mode = vks::Mode::underWater;
        const Vec3* const fog = raShaderConstantsFogColor();
        frame.fogColour[0] = fog->x;
        frame.fogColour[1] = fog->y;
        frame.fogColour[2] = fog->z;
    }
    else if (getHasCloudLayer() && getHasCloudLayer2() && m_cloudLayerCount > 1)
    {
        frame.mode = vks::Mode::dualClouds;
    }
    else
    {
        frame.mode = getHasCloudLayer() && m_cloudLayerCount ? vks::Mode::clouds : vks::Mode::noClouds;
        if (m_lightingBlend > 0.0f)   // SkyDomeNV3xLit, SkyDomeNV3xNoCloudsLit
        {
            frame.lightingBlend = m_lightingBlend;
            frame.lightingColour[0] = m_lightingColor.x;
            frame.lightingColour[1] = m_lightingColor.y;
            frame.lightingColour[2] = m_lightingColor.z;
        }
    }

    // The dome's world matrix before the projection, as the D3D9 body builds it: rotated about y,
    // moved to its position, scaled with its translation, then the camera's rotation only.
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
    const Mat4 inverseView = *dx9rend::rendererGetRenderView()->getInverseViewMatrixPtr();
    const Mat4 worldBeforeRotate = world;
    rendmath::rotMult(world, worldBeforeRotate, inverseView);
    for (int i = 0; i < 16; ++i)
    {
        frame.domeToView[i] = world.m[i];
        frame.domeToWorld[i] = worldBeforeRotate.m[i];
    }

    // The textures and the cloud parameters the D3D9 body sets for the layers it draws.
    frame.skyTexture = ::rendvk::texture::of(m_skyTextureTex);
    if (m_hasCloudLayer && m_cloudLayerCount)
    {
        frame.cloudTexture = ::rendvk::texture::of(m_cloudTextureTex);
        frame.texOffset[0] = m_texOffset.x;
        frame.texOffset[1] = m_texOffset.y;
        if (m_hasCloudLayer2 && m_cloudLayerCount > 1)
        {
            frame.cloudTexture2 = ::rendvk::texture::of(m_cloudTexture2Tex);
            frame.texOffset2[0] = m_texOffset2.x;
            frame.texOffset2[1] = m_texOffset2.y;
            frame.cloudLerp[0] = m_cloudLerpFactors.x;
            frame.cloudLerp[1] = m_cloudLerpFactors.y;
        }
        // x = the near fade distance, y = the span, not the far distance.
        frame.cloudFade[0] = m_fadeCloudsDistances.x;
        frame.cloudFade[1] = m_fadeCloudsDistances.y - m_fadeCloudsDistances.x;
    }

    // The geometry: the template's primitive type (D3DPT_TRIANGLELIST 4, D3DPT_TRIANGLESTRIP 5)
    // and the material's primitive count, from index 0.
    StaticMeshTemplate* const skyTemplate = asStaticMesh(m_skyTemplatePtr);
    const unsigned int type = skyTemplate->m_primitiveType;
    if (type != 4u && type != 5u)
    {
        ::rendvk::scene::skip("SkyDome (a primitive type other than a triangle list or strip)", "not planned");
        return;
    }
    frame.geometry = &skyTemplate->m_gpuGeometry;
    frame.strip = type == 5u;
    frame.indexCount = frame.strip ? m_skyMaterial->m_primitiveCount + 2u : m_skyMaterial->m_primitiveCount * 3u;

    vks::draw(*cmd, frame);
}
