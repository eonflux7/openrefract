// rend-rewrite M3.10, M4.3: the terrain surface (Material/TerrainSurface.h), evaluated into the lighting's
// inputs. Imported by the passes that draw it; no entry points of its own. Material/TerrainSurface.h
// gives the formulas. Native (README, Rules).
module terrainsurface;

import bindless;
import material;

// A puddle's surface (Material/TerrainSurface.h): what the water leaves of the ground's colour, and
// its roughness.
static const float kPuddleDarkening = 0.5;
static const float kPuddleRoughness = 0.05;

// A point on the terrain, in world space.
public struct TerrainPoint
{
    public float3 position;
    public float3 normal;        // the geometry's normal, unit length
    public float viewDistance;   // from the camera
};

// A terrain surface instance's whole block (Material/Blocks.h): the surface, then its layers.
public struct TerrainBlock
{
    public TerrainSurface surface;
    public TerrainLayer layers[kTerrainLayers];
};

// Where evaluateTerrain reads a block from (M6.11): the material buffer, or a copy in a uniform
// buffer, whose values the GPU keeps in its constant banks instead of registers.
public interface ITerrainBlock
{
    TerrainSurface surface();
    TerrainLayer layer(uint i);
};

// The block at row `address` of the material buffer `buffer` (bindless buffer index).
public struct StoredTerrainBlock : ITerrainBlock
{
    public uint buffer;
    public uint address;

    public TerrainSurface surface()
    {
        return g_buffers[buffer].Load<TerrainSurface>(address * kRowBytes);
    }

    public TerrainLayer layer(uint i)
    {
        return g_buffers[buffer].Load<TerrainLayer>((address + kTerrainSurfaceRows + i * kTerrainLayerRows) * kRowBytes);
    }
};

// The surface block at row `address` of the material buffer `buffer` (bindless buffer index).
public TerrainSurface loadTerrainSurface(uint buffer, uint address)
{
    StoredTerrainBlock b = { buffer, address };
    return b.surface();
}

// A texture coordinate and its screen gradients.
struct Coord
{
    float2 uv;
    float2 dx;
    float2 dy;
};

// The three planes' coordinates of a mapping (scale: top, side u, side v, side v offset), from the
// position and its screen derivatives: the planes facing x, y and z.
struct Planes
{
    Coord x;
    Coord y;
    Coord z;
};

Planes planes(float4 s, float3 p, float3 dpx, float3 dpy)
{
    Planes o;
    o.y.uv = p.xz * s.x;
    o.y.dx = dpx.xz * s.x;
    o.y.dy = dpy.xz * s.x;
    o.x.uv = float2(p.z * s.y, p.y * s.z + s.w);
    o.x.dx = float2(dpx.z * s.y, dpx.y * s.z);
    o.x.dy = float2(dpy.z * s.y, dpy.y * s.z);
    o.z.uv = float2(p.x * s.y, p.y * s.z + s.w);
    o.z.dx = float2(dpx.x * s.y, dpx.y * s.z);
    o.z.dy = float2(dpy.x * s.y, dpy.y * s.z);
    return o;
}

float4 sampleAt(uint texture, uint sampler, Coord c)
{
    return g_textures2D[texture].SampleGrad(g_samplers[sampler], c.uv, c.dx, c.dy);
}

float channel(float4 t, uint c)
{
    return c == 0 ? t.r : c == 1 ? t.g : c == 2 ? t.b : t.a;
}

// The plane weights of a normal: facing x, y, z.
public float3 terrainPlaneWeights(float3 n, float3 thresholds)
{
    const float3 b = max(abs(n) - thresholds, 0.0);
    const float total = b.x + b.y + b.z;
    return total > 0.0 ? b / total : float3(0.0, 1.0, 0.0);
}

// A map's coordinate at a world point, and its screen gradients: texel (i, j) centred at
// placement.xy + (i, j) / placement.zw.
Coord mapCoord(TerrainMap m, uint2 size, float3 p, float3 dpx, float3 dpy)
{
    const float2 scale = m.placement.zw / max(float2(size), 1.0);
    Coord c;
    c.uv = (p.xz - m.placement.xy) * scale + 0.5 / max(float2(size), 1.0);
    c.dx = dpx.xz * scale;
    c.dy = dpy.xz * scale;
    return c;
}

float4 sampleMap(TerrainMap m, uint sampler, float3 p, float3 dpx, float3 dpy, float4 absent)
{
    if (m.texture.x == 0)
        return absent;
    uint w, h;
    g_textures2D[m.texture.x].GetDimensions(w, h);
    return sampleAt(m.texture.x, sampler, mapCoord(m, uint2(w, h), p, dpx, dpy));
}

// The weights' slices at a world point (0 without the map).
void sampleWeights(TerrainMap m, uint sampler, float3 p, float3 dpx, float3 dpy, out float4 slices[kTerrainWeightSlices])
{
    for (uint i = 0; i < kTerrainWeightSlices; ++i)
        slices[i] = float4(0.0, 0.0, 0.0, 0.0);
    if (m.texture.x == 0)
        return;
    uint w, h, count;
    g_textures2DArray[m.texture.x].GetDimensions(w, h, count);
    const Coord c = mapCoord(m, uint2(w, h), p, dpx, dpy);
    const uint n = min(min(m.texture.y, count), kTerrainWeightSlices);
    for (uint i = 0; i < n; ++i)
        slices[i] = g_textures2DArray[m.texture.x].SampleGrad(g_samplers[sampler], float3(c.uv, float(i)), c.dx, c.dy);
}

// A layer's far colour: its fixed one, or its colour texture's mean (the last mip) times its factor.
float3 farColour(TerrainLayer l, uint sampler)
{
    if ((l.params.w & kTerrainFarFromMean) == 0)
        return l.fadeTo.rgb;
    if (l.textures.x == 0)
        return l.colour.rgb;
    uint w, h, levels;
    g_textures2D[l.textures.x].GetDimensions(0, w, h, levels);
    return l.colour.rgb * g_textures2D[l.textures.x].SampleLevel(g_samplers[sampler], float2(0.5, 0.5), float(levels - 1)).rgb;
}

// The unit vector of `v` made perpendicular to `n` (and to `t` if given); `fallback` if nothing is
// left.
float3 perpendicular(float3 v, float3 n, float3 fallback)
{
    const float3 p = v - n * dot(n, v);
    const float l = dot(p, p);
    return l > 1e-8 ? p * rsqrt(l) : fallback;
}

// The world normal of a normal map texel read on a plane whose u grows along `u` and v along `v`.
float3 planeNormal(float4 texel, float scale, float3 n, float3 u, float3 v)
{
    const float3 t = perpendicular(u, n, perpendicular(cross(v, n), n, float3(1.0, 0.0, 0.0)));
    const float3 b = perpendicular(v - t * dot(t, v), n, cross(n, t));
    const float3x3 frame = float3x3(t, b, n);
    return toWorld(frame, decodeNormal(texel, scale));
}

// A projected colour: the top texture on the top plane, the side texture on the others.
float4 projected(uint top, uint side, uint sampler, uint projection, Planes c, float3 w)
{
    const float4 y = sampleAt(top, sampler, c.y);
    if (projection != kProjectionTriplanar)
        return y;
    return sampleAt(side, sampler, c.x) * w.x + y * w.y + sampleAt(side, sampler, c.z) * w.z;
}

// A projected normal map in world space.
float3 projectedNormal(uint top, uint side, uint sampler, uint projection, Planes c, float3 w, float4 s,
                       float normalScale, float3 n)
{
    const float su = s.y < 0.0 ? -1.0 : 1.0;
    const float sv = s.z < 0.0 ? -1.0 : 1.0;
    const float st = s.x < 0.0 ? -1.0 : 1.0;
    const float3 y = planeNormal(sampleAt(top, sampler, c.y), normalScale, n, float3(st, 0.0, 0.0), float3(0.0, 0.0, st));
    if (projection != kProjectionTriplanar)
        return y;
    const float3 x = planeNormal(sampleAt(side, sampler, c.x), normalScale, n, float3(0.0, 0.0, su), float3(0.0, sv, 0.0));
    const float3 z = planeNormal(sampleAt(side, sampler, c.z), normalScale, n, float3(su, 0.0, 0.0), float3(0.0, sv, 0.0));
    return normalize(x * w.x + y * w.y + z * w.z);
}

// The surface's inputs at `p`, its shadow input and its baked light (lux; M6.7); the block is the
// instance at `address` of `buffer`. Textures are sampled with gradients from the position's screen derivatives, so a call
// in divergent control flow is defined.
public SurfaceInputs evaluateTerrain(uint buffer, uint address, TerrainPoint p, out float shadow, out float3 bakedLight)
{
    StoredTerrainBlock b = { buffer, address };
    return evaluateTerrain(b, p, shadow, bakedLight);
}

// evaluateTerrain for a block read through `block`.
public SurfaceInputs evaluateTerrain<B : ITerrainBlock>(B block, TerrainPoint p, out float shadow, out float3 bakedLight)
{
    const TerrainSurface m = block.surface();
    const uint layerSampler = m.header.y;
    const uint mapSampler = m.header.z;
    const float3 dpx = ddx(p.position);
    const float3 dpy = ddy(p.position);
    const float3 n = p.normal;
    const float3 w = terrainPlaneWeights(n, m.triplanar.xyz);

    const float span = m.fade.y - m.fade.x;
    const float fade = span > 0.0 ? saturate((p.viewDistance - m.fade.x) / span) : (p.viewDistance < m.fade.x ? 0.0 : 1.0);
    const float farRoughness = m.fade.z;
    const float farSpecular = m.fade.w;

    float3 detail = float3(1.0, 1.0, 1.0);
    float roughness = farRoughness;
    float specular = farSpecular;
    float3 normal = n;
    const uint layers = min(m.header.x, kTerrainLayers);
    if (layers != 0 && m.weights.texture.x != 0)
    {
        float4 slices[kTerrainWeightSlices];
        sampleWeights(m.weights, mapSampler, p.position, dpx, dpy, slices);
        float3 colourSum = float3(0.0, 0.0, 0.0);
        float roughnessSum = 0.0;
        float specularSum = 0.0;
        float3 normalSum = float3(0.0, 0.0, 0.0);
        float total = 0.0;
        for (uint i = 0; i < layers; ++i)
        {
            const TerrainLayer l = block.layer(i);
            const float weight = l.params.y < kTerrainWeightSlices ? channel(slices[l.params.y], l.params.z) : 0.0;
            if (weight <= 0.0)
                continue;
            float3 colour = farColour(l, layerSampler);
            float layerRoughness = l.fadeTo.w;
            float layerSpecular = l.shape.z;
            float3 layerNormal = n;
            if (fade < 1.0)
            {
                // Near the view: the layer's own textures, blended towards its far values.
                const Planes c = planes(l.scale, p.position, dpx, dpy);
                float3 near = l.colour.rgb;
                float puddle = 0.0;
                if (l.textures.x != 0)
                {
                    const float4 t = projected(l.textures.x, l.textures.z != 0 ? l.textures.z : l.textures.x,
                                               layerSampler, l.params.x, c, w);
                    near *= t.rgb;
                    puddle = saturate(t.a * l.shape.w) * (1.0 - fade);
                }
                colour = lerp(near, colour, fade);
                layerRoughness = lerp(l.colour.w, layerRoughness, fade);
                layerSpecular = lerp(l.shape.y, layerSpecular, fade);
                if (l.textures.y != 0)
                    layerNormal = projectedNormal(l.textures.y, l.textures.w != 0 ? l.textures.w : l.textures.y,
                                                  layerSampler, l.params.x, c, w, l.scale, l.shape.x, n);
                // A puddle: still water over the layer, smooth, flat and darkening it.
                if (puddle > 0.0)
                {
                    colour *= lerp(1.0, kPuddleDarkening, puddle);
                    layerRoughness = lerp(layerRoughness, kPuddleRoughness, puddle);
                    layerSpecular = lerp(layerSpecular, 1.0, puddle);
                    layerNormal = normalize(lerp(layerNormal, n, puddle));
                }
            }
            colourSum += weight * colour;
            roughnessSum += weight * layerRoughness;
            specularSum += weight * layerSpecular;
            normalSum += weight * layerNormal;
            total += weight;
        }
        // Weights meant to sum to 1 can exceed it after compression: scaled back.
        if (total > 1.0)
        {
            colourSum /= total;
            roughnessSum /= total;
            specularSum /= total;
            normalSum /= total;
        }
        const float rest = saturate(1.0 - total);
        detail = colourSum + rest;
        roughness = roughnessSum + rest * farRoughness;
        specular = specularSum + rest * farSpecular;
        const float3 blended = normalSum + rest * n;
        const float3 faded = lerp(dot(blended, blended) > 0.0 ? normalize(blended) : n, n, fade);
        normal = dot(faded, faded) > 0.0 ? normalize(faded) : n;
    }

    const float4 one = float4(1.0, 1.0, 1.0, 1.0);
    float3 colour = sampleMap(m.macro, mapSampler, p.position, dpx, dpy, one).rgb * detail;
    const float4 strength = sampleMap(m.strength, mapSampler, p.position, dpx, dpy, one);
    for (uint v = 0; v < kTerrainVariations; ++v)
    {
        const uint texture = m.variation[v].x;
        if (texture == 0)
            continue;
        const uint channels = m.variation[v].y;
        const Planes c = planes(m.variationScale[v], p.position, dpx, dpy);
        float value = channel(sampleAt(texture, layerSampler, c.y), channels & 0xFF);
        if (m.variation[v].z == kProjectionTriplanar)
        {
            const uint side = (channels >> 8) & 0xFF;
            value = channel(sampleAt(texture, layerSampler, c.x), side) * w.x + value * w.y +
                    channel(sampleAt(texture, layerSampler, c.z), side) * w.z;
        }
        const float s = channel(strength, (channels >> 16) & 0xFF) * lerp(m.variationShape[v].x, 1.0, fade);
        colour *= pow(max(lerp(1.0, 2.0 * value, s), 0.0), m.variationShape[v].y);
    }

    const float4 baked = sampleMap(m.baked, mapSampler, p.position, dpx, dpy, one);
    const uint shadowChannel = m.baked.texture.y & 0xFF;
    const uint occlusionChannel = (m.baked.texture.y >> 8) & 0xFF;
    shadow = shadowChannel < 4 ? channel(baked, shadowChannel) : 1.0;
    const uint lightChannel = (m.baked.texture.y >> 16) & 0xFF;
    bakedLight = lightChannel < 4 ? m.bakedLight.rgb * channel(baked, lightChannel) : float3(0.0, 0.0, 0.0);

    SurfaceInputs o;
    o.transmission = float3(0.0, 0.0, 0.0);
    o.reflectance = kDielectricF0;
    o.baseColour = colour;
    o.alpha = 1.0;
    o.normal = normal;
    o.geometricNormal = n;
    o.volumeNormal = float3(0.0, 0.0, 0.0);
    o.roughness = roughness;
    o.specularOcclusion = specular;
    o.metalness = 0.0;
    o.occlusion = occlusionChannel < 4 ? channel(baked, occlusionChannel) : 1.0;
    o.clipped = false;
    return o;
}
