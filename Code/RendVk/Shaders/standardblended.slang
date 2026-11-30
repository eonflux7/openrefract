// rend-rewrite M5.2: the standard surface (Material/Standard.h) in the GPU scene's one blended
// pipeline (blended.slang): its texture coordinates and its surface for a blended draw, as
// standardscene.slang reads them for its own pipelines. Registered by gpuscene::prepare. Native
// (README, Rules).
module standardblended;

import bindless;
import material;
import standard;
import meshscene;

// The main set (animated when the material says so) in uv01.xy, the detail set in uv01.zw.
public BlendedTexcoords standardblendedTexcoords(MeshPush push, MeshDraw d, MeshGeometry g, uint vertex)
{
    const StandardSurface m = loadStandard(push.materialBuffer, d.material);
    const uint2 sets = standardTexcoordSets(m);
    BlendedTexcoords t;
    t.uv01 = float4(meshMaterialTexcoord(push, d, g, sets.x, standardAnimationSet(m), vertex),
                    meshTexcoord(g, sets.y, vertex));
    t.uv23 = float4(0.0, 0.0, 0.0, 0.0);
    return t;
}

public SurfaceInputs standardblendedSurface(MeshPush push, MeshDraw d, SurfacePoint p, BlendedTexcoords t)
{
    SurfacePoint q = p;
    q.uv = t.uv01.xy;
    q.detailUv = t.uv01.zw;
    return evaluateStandard(loadStandard(push.materialBuffer, d.material), q);
}
