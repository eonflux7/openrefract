// rend-rewrite M6.5: the depth views' debug inset (Scene/DepthViews.cpp, BF2_REND_VK_DEPTH_DEBUG): one
// view's depth drawn over the finished image in a square at the lower right. Each pixel reads the
// texel under it: brighter the nearer the point is to the view than the view's centre, shaded by the
// slope of the depth around it, so shapes stand out; dark blue where nothing was drawn (the far
// plane). Native (README, Rules).
import bindless;

// DepthViews.cpp, Push.
struct Push
{
    uint depth;  // the view's depth target, reverse-Z
    uint width;
    uint height;
    uint orthographic;
    float insetX;  // pixels
    float insetY;
    float insetSide;
    float nearPlane;
    float targetWidth;
    float targetHeight;
    float farPlane;
    float centre;  // the distance along the view of its centre
    float window;  // metres nearer than the centre at which it is white
    float texelX;  // a texel's size in metres (orthographic)
    float texelY;
    float zoom;  // the inset shows the view's middle 1 / zoom
    uint layer;  // the view's layer of an array target (M6.6)
    uint array;  // 1: the target is read as an array (g_textures2DArray)
    uint pad[2];
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct InsetOut
{
    float4 position : SV_Position;
    float2 uv : UV;
};

// Two triangles over the inset.
[shader("vertex")]
InsetOut insetVs(uint id : SV_VertexID)
{
    const float2 corners[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1)};
    const float2 c = corners[id];
    const float2 pixel = float2(push.insetX, push.insetY) + c * push.insetSide;
    InsetOut o;
    o.position = float4(pixel / float2(push.targetWidth, push.targetHeight) * 2.0 - 1.0, 0.0, 1.0);
    o.uv = c;
    return o;
}

// The distance along the view of a stored depth: reverse-Z, linear for an orthographic view.
float viewDistance(float d)
{
    if (push.orthographic != 0)
        return push.nearPlane + (1.0 - d) * (push.farPlane - push.nearPlane);
    return push.nearPlane * push.farPlane / (push.nearPlane + d * (push.farPlane - push.nearPlane));
}

float depthAt(int2 texel)
{
    const int2 at = clamp(texel, int2(0, 0), int2(int(push.width) - 1, int(push.height) - 1));
    if (push.array != 0)
        return g_textures2DArray[push.depth].Load(int4(at, push.layer, 0)).r;
    return g_textures2D[push.depth].Load(int3(at, 0)).r;
}

[shader("fragment")]
float4 insetPs(InsetOut i) : SV_Target0
{
    const float2 uv = 0.5 + (i.uv - 0.5) / max(push.zoom, 1.0);
    const int2 texel = int2(uv * float2(push.width, push.height));
    const float d = depthAt(texel);
    if (d <= 0.0)
        return float4(0.02, 0.03, 0.12, 1.0);
    const float z = viewDistance(d);
    const float near = saturate(0.5 + 0.5 * (push.centre - z) / push.window);
    // The slope from the neighbours, as metres per metre across the view (per texel for a perspective
    // view), lit from the upper left.
    const float zx = viewDistance(depthAt(texel + int2(1, 0))) - viewDistance(depthAt(texel - int2(1, 0)));
    const float zy = viewDistance(depthAt(texel + int2(0, 1))) - viewDistance(depthAt(texel - int2(0, 1)));
    const float2 scale = push.orthographic != 0 ? 0.5 / max(float2(push.texelX, push.texelY), 1e-4) : float2(0.5, 0.5);
    const float3 n = normalize(float3(zx * scale.x, zy * scale.y, -1.0));
    const float relief = saturate(dot(n, normalize(float3(0.5, 0.5, -1.0))));
    const float grey = 0.15 + 0.45 * near + 0.4 * relief;
    return float4(grey, grey, grey, 1.0);
}
