// rend-rewrite M6.9: the Vulkan SkyDome::drawFlare. Included by Code/BF2/Geom/SkyDome.cpp in place of
// the D3D9 body; not a translation unit of its own, so it uses that file's helpers.
//
// The D3D9 body measures the flare with an occlusion query in pass 1 and draws it in pass 2, after the
// world half. Here pass 1 hands the flare over as a native glare sprite (Adapter/Flare.h), which the
// world half draws into the scene after it (Glare/Glare.h: the visibility from the depth on the GPU);
// other passes do nothing. What the D3D9 body decides stays: the flare's template and the mode's
// early out, no flare under water, the direction (Skydome.flareDirection when the sum of its
// components reaches 0.01, else the sky light's) and the placement along it, the dome scale times
// -0.001 from the camera, which becomes the direction towards the sprite; its angle is the flare
// template's half side at that distance, its texture the flare texture, its luminance the sky's
// units (the environment's intensity, as Sky/Sky.h converts the dome), and the angle fade by the
// view's axis is retail's (cosine + flareAngleFadeAdd, times flareAngleFadeMul).
// Left out: the occlusion query and its reference frames, which the sprite's visibility replaces;
// flareFadeAdd and flareFadeMul, which act on the query's ratio (0 and 1 unless the console sets
// them; no vanilla level does), logged once when they differ; the profiler and the temporary far
// plane. Design: docs/subsystems/renderer/ (M6.9).

void SkyDome::drawFlare(int mode)
{
    if (!m_hasFlare || !m_flareTemplatePtr || mode != 1)
        return;

    float waterLevel = -1000.0f;
    if (world::IHeightmapCluster* const cluster = heightmapCluster())
        waterLevel = cluster->getSeaWaterLevel();
    dx9rend::IRenderView* const view = dx9rend::rendererGetRenderView();
    if (view->getViewMatrixPtr()->m[13] < waterLevel)
        return;

    // The direction as the D3D9 body takes it: the configured one negated, else the sky light's.
    Vec3 direction;
    direction.x = 0.0f;
    direction.y = 0.0f;
    direction.z = 0.0f;
    if (!(m_flareDirection.z + m_flareDirection.y + m_flareDirection.x < kFlareDirectionEpsilon))
        vec3Negate(direction, m_flareDirection);
    else if (world::LightSource* const skyLight = g_LightManager->getSkyLight())
        direction = *skyLightGetDirection(skyLight);

    // The placement: the camera plus the direction times the dome scale times -0.001.
    const float distanceScale = m_domeScale * g_flareDistanceScale;
    ::rendvk::retail::Flare flare;
    flare.direction[0] = direction.x * distanceScale;
    flare.direction[1] = direction.y * distanceScale;
    flare.direction[2] = direction.z * distanceScale;
    const float distance = std::sqrt(flare.direction[0] * flare.direction[0] + flare.direction[1] * flare.direction[1] +
                                     flare.direction[2] * flare.direction[2]);
    if (distance <= 0.0f)
        return;

    // The sprite's half side: the flare template's largest half extent across the billboard (its x and
    // y, the rows the D3D9 body points along the view's axes).
    StaticMeshTemplate* const flareTemplate = asStaticMesh(m_flareTemplatePtr);
    const MeshBounds& bounds = flareTemplate->m_bounds;
    const float width = bounds.max.x - bounds.min.x;
    const float height = bounds.max.y - bounds.min.y;
    const float halfSide = 0.5f * (width > height ? width : height);
    flare.halfAngle = halfSide / distance;
    flare.texture = ::rendvk::texture::of(m_flareTextureTex);
    flare.luminance = ::rendvk::scene::light().exposure.w;
    if (g_flareAngleFadeEnabled)
    {
        flare.angleFadeScale = m_flareAngleFadeMul;
        flare.angleFadeOffset = m_flareAngleFadeAdd;
    }
    if (m_flareFadeAdd != 0.0f || m_flareFadeMul != 1.0f)
        ::rendvk::scene::skip("SkyDome flareFadeAdd and flareFadeMul (they scale the occlusion query's ratio)",
                              "not planned");
    ::rendvk::retail::flareSet(flare);
}
