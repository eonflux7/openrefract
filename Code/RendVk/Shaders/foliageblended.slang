// rend-rewrite M5.4: the foliage surface (Material/Foliage.h) in the GPU scene's one blended
// pipeline (blended.slang), as standardblended.slang gives the standard surface's: its texture
// coordinates in uv01.xy and the vertex's occlusion in uv01.z, and its surface. Registered by
// gpuscene::prepare. Native (README, Rules).
module foliageblended;

import bindless;
import material;
import foliage;
import meshscene;

public BlendedTexcoords foliageblendedTexcoords(MeshPush push, MeshDraw d, MeshGeometry g, uint vertex)
{
    const FoliageSurface m = loadFoliage(push.materialBuffer, d.material);
    float occlusion = 1.0;
    if (g.foliage.stride != 0)
        occlusion = loadElement(g.header.x, g.foliage.offset + vertex * g.foliage.stride, g.foliage.type).z;
    BlendedTexcoords t;
    t.uv01 = float4(meshTexcoord(g, foliageTexcoordSet(m), vertex), occlusion, 0.0);
    t.uv23 = float4(0.0, 0.0, 0.0, 0.0);
    return t;
}

public SurfaceInputs foliageblendedSurface(MeshPush push, MeshDraw d, SurfacePoint p, BlendedTexcoords t)
{
    SurfacePoint q = p;
    q.uv = t.uv01.xy;
    q.detailUv = t.uv01.xy;
    return evaluateFoliage(loadFoliage(push.materialBuffer, d.material), q, t.uv01.z);
}
