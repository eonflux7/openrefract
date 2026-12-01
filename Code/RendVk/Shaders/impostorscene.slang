// rend-rewrite M5.12: the impostor surface (Impostor/Impostor.h) in the scene pass: a GPU scene
// instance's last level drawn as one quad facing the camera over its bounding sphere, showing the
// atlas's views around the direction to the camera, lit as the surface it stands for and writing the
// depth its views recorded. The quad's geometry (Impostor.cpp, quad) holds only its corners as
// texture coordinates; the instance's transform places the sphere. Not swayed by the wind: an
// impostor is drawn too small for the sway to show. Since M6.5 it is drawn into the depth views too
// (psDepth): an orthographic view's quad faces along its direction. Native (README, Rules).
import bindless;
import frame;
import material;
import lighting;
import meshscene;

#include "Impostor/Blocks.h"

[[vk::push_constant]] ConstantBuffer<MeshPush> push;

ImpostorSurface loadImpostor(uint buffer, uint address)
{
    return g_buffers[buffer].Load<ImpostorSurface>(address * kRowBytes);
}

struct VsOut
{
    float4 position : SV_Position;
    nointerpolation uint draw : DRAW;
    float3 local : LOCAL;  // the quad's point in the mesh's space
    nointerpolation float3 localCamera : CAMERA;
    nointerpolation float3 toCamera : TOCAMERA;  // from the sphere's centre, unit, in the mesh's space
    float2 corner : CORNER;                      // -1 to 1 across the quad
};

// The transform's linear part, as rows: world = mul(rows, p) + origin.
float3 applyInverse(float3 r0, float3 r1, float3 r2, float3 v)
{
    const float3 c0 = cross(r1, r2);
    const float3 c1 = cross(r2, r0);
    const float3 c2 = cross(r0, r1);
    const float det = dot(r0, c0);
    return (c0 * v.x + c1 * v.y + c2 * v.z) / (abs(det) > 1e-12 ? det : 1e-12);
}

[shader("vertex")]
VsOut vsMain(uint vertex : SV_VulkanVertexID, uint draw : SV_VulkanInstanceID)
{
    const MeshDraw d = loadMeshDraw(push, draw);
    const MeshGeometry g = loadMeshGeometry(push, d.mesh);
    const MeshTransform t = loadMeshTransform(push, d.instance);
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const ImpostorSurface m = loadImpostor(push.materialBuffer, d.material);
    const float2 corner = meshTexcoord(g, 0, vertex) * 2.0 - 1.0;

    const float3 r0 = t.column[0].xyz;
    const float3 r1 = t.column[1].xyz;
    const float3 r2 = t.column[2].xyz;
    const float3 origin = float3(t.column[0].w, t.column[1].w, t.column[2].w);
    const float3 centre = float3(dot(r0, m.sphere.xyz), dot(r1, m.sphere.xyz), dot(r2, m.sphere.xyz)) + origin;
    const float scale = max(length(float3(r0.x, r1.x, r2.x)), max(length(float3(r0.y, r1.y, r2.y)), length(float3(r0.z, r1.z, r2.z))));
    const float radius = m.sphere.w * scale;

    // A quad through the centre facing the camera, grown to cover the sphere's outline in perspective.
    // An orthographic view (a depth view's, M6.5) has no eye: the camera is put far back along its
    // direction (the world-to-view matrix's z column), where the rays are parallel to it.
    float3 camera = f.cameraPosition.xyz;
    if (all(f.viewProjection[3].xyz == float3(0.0, 0.0, 0.0)))
        camera = centre - normalize(f.worldToView[2].xyz) * max(radius * 1000.0, 1000.0);
    const float3 toCamera = camera - centre;
    const float distance = max(length(toCamera), 1e-3);
    const float3 forward = toCamera / distance;
    const float grow = distance > radius * 1.05 ? min(distance / sqrt(distance * distance - radius * radius), 2.0) : 2.0;
    const float3 up = abs(forward.y) > 0.999 ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);
    const float3 right = normalize(cross(up, forward));
    const float3 along = cross(forward, right);
    const float3 world = centre + (right * corner.x + along * corner.y) * (radius * grow);

    VsOut o;
    o.draw = draw;
    o.position = worldToClip(f, world);
    o.local = applyInverse(r0, r1, r2, world - origin);
    o.localCamera = applyInverse(r0, r1, r2, camera - origin);
    o.toCamera = normalize(o.localCamera - m.sphere.xyz);
    o.corner = corner;
    return o;
}

// The grid's octahedral mapping (Impostor.cpp, gridDirection) and its inverse.
float3 gridDirection(float2 uv, bool hemisphere)
{
    const float2 e = uv * 2.0 - 1.0;
    float x, z;
    if (hemisphere)
    {
        x = 0.5 * (e.x + e.y);
        z = 0.5 * (e.x - e.y);
    }
    else
    {
        x = e.x;
        z = e.y;
    }
    const float y = 1.0 - abs(x) - abs(z);
    if (!hemisphere && y < 0.0)
    {
        const float ox = x;
        x = (1.0 - abs(z)) * (ox >= 0.0 ? 1.0 : -1.0);
        z = (1.0 - abs(ox)) * (z >= 0.0 ? 1.0 : -1.0);
    }
    return normalize(float3(x, y, z));
}

float2 gridCoordinates(float3 dir, bool hemisphere)
{
    if (hemisphere)
    {
        dir.y = max(dir.y, 0.0);
        const float2 p = dir.xz / max(abs(dir.x) + dir.y + abs(dir.z), 1e-6);
        return float2(p.x + p.y, p.x - p.y) * 0.5 + 0.5;
    }
    float2 p = dir.xz / max(abs(dir.x) + abs(dir.y) + abs(dir.z), 1e-6);
    if (dir.y < 0.0)
        p = (1.0 - abs(p.yx)) * select(p >= 0.0, float2(1.0, 1.0), float2(-1.0, -1.0));
    return p * 0.5 + 0.5;
}

// What the views give a pixel, weighted by their coverage.
struct Gather
{
    float coverage;
    float3 colour;
    float3 normal;
    float share;
    float3 point;
};

// Adds view `view` of the grid with weight `weight`: read where the pixel's ray (from `camera`
// along `ray`, in the mesh's space) meets the view's plane through the sphere's centre.
void addView(ImpostorSurface m, uint2 view, float weight, float3 camera, float3 ray, float2 gradX, float2 gradY,
             inout Gather g)
{
    if (weight <= 0.0)
        return;
    const float views = m.grid.x;
    const float3 dir = gridDirection(float2(view) / (views - 1.0), m.grid.y > 0.0);
    const float3 zAxis = -dir;
    const float3 up = abs(dir.y) > 0.999 ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);
    const float3 xAxis = normalize(cross(up, zAxis));
    const float3 yAxis = cross(zAxis, xAxis);
    const float3 centre = m.sphere.xyz;
    const float radius = m.sphere.w;
    const float facing = dot(ray, dir);
    if (abs(facing) < 1e-4)
        return;
    const float3 p = camera + ray * (dot(centre - camera, dir) / facing);
    const float3 offset = p - centre;
    const float2 uv = float2(0.5 + 0.5 * dot(offset, xAxis) / radius, 0.5 - 0.5 * dot(offset, yAxis) / radius);
    if (any(uv < 0.0) || any(uv > 1.0))
        return;
    const float frame = m.atlas.x;
    const float atlas = m.atlas.y;
    const float2 texel = clamp(uv * frame, 0.5, frame - 0.5);
    const float2 at = (float2(view) * frame + texel) / atlas;
    const SamplerState s = g_samplers[m.maps.z];
    const float4 albedo = g_textures2D[m.maps.x].SampleGrad(s, at, gradX, gradY);
    const float4 nd = g_textures2D[m.maps.y].SampleGrad(s, at, gradX, gradY);
    const float a = albedo.a * weight;
    g.coverage += a;
    g.colour += meshSrgbToLinear(albedo.rgb) * a;
    g.normal += meshOctDecode(nd.xy) * a;
    g.share += nd.w * a;
    g.point += (p + dir * ((2.0 * nd.z - 1.0) * radius)) * a;
}

// What the views give the pixel at `i`; false where it is not covered (or dithered out), which the
// caller discards.
bool gatherViews(VsOut i, MeshDraw d, ImpostorSurface m, out Gather g)
{
    // The quad maps onto a view about one to one: its corners' gradients in atlas units.
    const float2 gradX = ddx(i.corner) * (0.5 * m.atlas.x / max(m.atlas.y, 1.0));
    const float2 gradY = ddy(i.corner) * (0.5 * m.atlas.x / max(m.atlas.y, 1.0));
    g.coverage = 0.0;
    g.colour = float3(0.0, 0.0, 0.0);
    g.normal = float3(0.0, 0.0, 0.0);
    g.share = 0.0;
    g.point = float3(0.0, 0.0, 0.0);
    if (meshDithered(push, d, i.position) || m.grid.w == 0.0)
        return false;
    const bool hemisphere = m.grid.y > 0.0;

    // The three grid points around the direction to the camera, with their barycentric weights.
    const float last = m.grid.x - 1.0;
    const float2 grid = gridCoordinates(i.toCamera, hemisphere) * last;
    const float2 cell = clamp(floor(grid), 0.0, last - 1.0);
    const float2 fr = grid - cell;
    uint2 v0, v1, v2;
    float3 w;
    if (fr.x + fr.y < 1.0)
    {
        v0 = uint2(cell);
        v1 = uint2(cell + float2(1.0, 0.0));
        v2 = uint2(cell + float2(0.0, 1.0));
        w = float3(1.0 - fr.x - fr.y, fr.x, fr.y);
    }
    else
    {
        v0 = uint2(cell + float2(1.0, 1.0));
        v1 = uint2(cell + float2(0.0, 1.0));
        v2 = uint2(cell + float2(1.0, 0.0));
        w = float3(fr.x + fr.y - 1.0, 1.0 - fr.x, 1.0 - fr.y);
    }
    const float3 ray = normalize(i.local - i.localCamera);
    addView(m, v0, w.x, i.localCamera, ray, gradX, gradY, g);
    addView(m, v1, w.y, i.localCamera, ray, gradX, gradY, g);
    addView(m, v2, w.z, i.localCamera, ray, gradX, gradY, g);
    return g.coverage >= m.grid.z && g.coverage > 0.0;
}

// The world point the views give, from the instance's transform.
float3 gatheredPoint(MeshDraw d, Gather g, out float3 local)
{
    const MeshTransform t = loadMeshTransform(push, d.instance);
    local = g.point / g.coverage;
    return float3(dot(float4(local, 1.0), t.column[0]), dot(float4(local, 1.0), t.column[1]),
                  dot(float4(local, 1.0), t.column[2]));
}

// The lit colour of the point the views give, and its depth; the local lights only where `localLit`
// (M6.7, as meshShade).
SceneOut shadeImpostor(VsOut i, out float depth, bool localLit)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    const ImpostorSurface m = loadImpostor(push.materialBuffer, d.material);
    Gather g;
    if (!gatherViews(i, d, m, g))
        discard;
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    const MeshTransform t = loadMeshTransform(push, d.instance);
    float3 local;
    const float3 world = gatheredPoint(d, g, local);
    const float3 n = g.normal / g.coverage;
    float3 normal = float3(dot(n, t.column[0].xyz), dot(n, t.column[1].xyz), dot(n, t.column[2].xyz));
    normal = dot(normal, normal) > 1e-8 ? normalize(normal) : float3(0.0, 1.0, 0.0);

    SurfaceInputs s;
    s.baseColour = saturate(g.colour / g.coverage);
    s.alpha = 1.0;
    s.normal = normal;
    s.geometricNormal = normal;
    s.volumeNormal = float3(0.0, 0.0, 0.0);
    s.roughness = m.surface.x;
    s.metalness = 0.0;
    s.occlusion = 1.0;
    s.specularOcclusion = m.surface.y;
    s.transmission = min(s.baseColour * (2.0 * g.share / g.coverage) * m.transmission.rgb, 1.0 - s.baseColour);
    s.reflectance = kDielectricF0;
    s.clipped = false;
    MeshBaked b;
    b.occlusion = 1.0;
    b.shadow = 1.0;
    b.irradiance = float3(0.0, 0.0, 0.0);
    const float4 clip = worldToClip(f, world);
    depth = saturate(clip.z / clip.w);
    // The motion (M6.4): the point the views gave, placed by the instance's previous transform.
    const MeshTransform before = loadMeshPreviousTransform(push, d.instance);
    const float3 previous = float3(dot(float4(local, 1.0), before.column[0]), dot(float4(local, 1.0), before.column[1]),
                                   dot(float4(local, 1.0), before.column[2]));
    return sceneOut(meshShade(f, d, s, world, i.position.xy, b, localLit),
                    sceneMotion(f, i.position, worldToPreviousClip(f, previous)));
}

[shader("fragment")]
SceneOut psMain(VsOut i, out float depth : SV_Depth)
{
    return shadeImpostor(i, depth, true);
}

// Without the local lights (M6.7, Scene.h kUnlitPass): where no listed light reaches.
[shader("fragment")]
SceneOut psMainUnlit(VsOut i, out float depth : SV_Depth)
{
    return shadeImpostor(i, depth, false);
}

// The depth views (M6.5, Scene.h kDepthViewPass): the views' coverage and the depth of the point
// they give, unshaded.
[shader("fragment")]
void psDepth(VsOut i, out float depth : SV_Depth)
{
    const MeshDraw d = loadMeshDraw(push, i.draw);
    const ImpostorSurface m = loadImpostor(push.materialBuffer, d.material);
    Gather g;
    if (!gatherViews(i, d, m, g))
        discard;
    const FrameConstants f = loadFrame(push.frameBuffer, push.frameOffset);
    float3 local;
    const float4 clip = worldToClip(f, gatheredPoint(d, g, local));
    depth = saturate(clip.z / clip.w);
}
