// rend-rewrite M5.2: the retail static layers (Import/StaticLayersBlock.h) in the GPU scene's one
// blended pipeline (blended.slang), as staticlayersscene.slang reads them for its own pipelines: the
// block's four texture coordinate sets. Registered by the retail import layer (Import/StaticMesh.cpp).
module staticlayersblended;

import bindless;
import material;
import staticlayers;
import meshscene;

// The base and detail sets in uv01, the dirt and crack sets in uv23.
public BlendedTexcoords staticlayersblendedTexcoords(MeshPush push, MeshDraw d, MeshGeometry g, uint vertex)
{
    const StaticLayers m = loadStaticLayers(push.materialBuffer, d.material);
    BlendedTexcoords t;
    t.uv01 = float4(meshTexcoord(g, m.sets.x, vertex), meshTexcoord(g, m.sets.y, vertex));
    t.uv23 = float4(meshTexcoord(g, m.sets.z, vertex), meshTexcoord(g, m.sets.w, vertex));
    return t;
}

public SurfaceInputs staticlayersblendedSurface(MeshPush push, MeshDraw d, SurfacePoint p, BlendedTexcoords t)
{
    SurfacePoint q = p;
    q.uv = t.uv01.xy;
    q.detailUv = t.uv01.zw;
    StaticLayersUv uv;
    uv.base = t.uv01.xy;
    uv.detail = t.uv01.zw;
    uv.dirt = t.uv23.xy;
    uv.crack = t.uv23.zw;
    return evaluateStaticLayers(loadStaticLayers(push.materialBuffer, d.material), q, uv);
}
