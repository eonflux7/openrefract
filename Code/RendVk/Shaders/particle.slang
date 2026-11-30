// rend-rewrite M5.9: what the particles' passes share (Particle/Particle.h): the records'
// loads, the hash new particles draw their ranges from, the curves, the particle's place in the
// world and the sun's visibility over the ground. Imported by particlesim.slang and particledraw.slang;
// no entry points of its own. The records' layouts are Particle/Blocks.h's, which frame.slang
// includes. Native (README, Rules).
module particle;

import bindless;
import frame;

// GpuScene.h, kQuadRecord: the bit a quad record's first word carries.
public static const uint kParticleQuad = 0x80000000;

public uint particleHash(uint x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

// A number in [0, 1) from a hash.
public float particleUnit(uint h)
{
    return float(h >> 8) * (1.0 / 16777216.0);
}

// The seed of a particle: its instance's seed and its ordinal.
public uint particleSeed(uint instanceSeed, uint ordinal)
{
    return particleHash(instanceSeed ^ particleHash(ordinal * 0x9E3779B9u + 0x7F4A7C15u));
}

// The `n`-th number in [0, 1) of a particle's seed.
public float particleRandom(uint seed, uint n)
{
    return particleUnit(particleHash(seed + n * 0x68E31DA4u));
}

public ParticleRecord loadParticle(uint pool, uint slot)
{
    return g_buffers[pool].Load<ParticleRecord>(slot * kParticleRecordBytes);
}

public ParticleEmitterRecord loadEmitter(uint buffer, uint index)
{
    return g_buffers[buffer].Load<ParticleEmitterRecord>(index * kParticleEmitterBytes);
}

public ParticleInstanceRecord loadInstance(uint buffer, uint index)
{
    return g_buffers[buffer].Load<ParticleInstanceRecord>(index * kParticleInstanceBytes);
}

public bool particleAlive(ParticleRecord p)
{
    return p.velocity.w > 0.0 && p.position.w < p.velocity.w;
}

public uint particleOrdinal(ParticleRecord p)
{
    return asuint(p.shape.w);
}

// The pool slot of an instance's particle `ordinal`.
public uint particleSlot(ParticleInstanceRecord r, uint ordinal)
{
    return r.ring.x + ordinal % max(r.ring.y, 1u);
}

// The particle's age as a share of its life, 0..1.
public float particleLife(ParticleRecord p)
{
    return saturate(p.position.w / max(p.velocity.w, 1e-6));
}

float4 curveRow(uint curves, uint first, float t)
{
    const float x = saturate(t) * float(kParticleCurveSamples - 1);
    const uint i = min(uint(x), kParticleCurveSamples - 2);
    const float4 a = g_buffers[curves].Load<float4>((first + i) * 16);
    const float4 b = g_buffers[curves].Load<float4>((first + i + 1) * 16);
    return lerp(a, b, x - float(i));
}

// The curves at life share `t`: (colour r, g, b, opacity) and (size, spin, gravity, drag).
public float4 particleColourCurve(uint curves, ParticleEmitterRecord e, float t)
{
    return curveRow(curves, e.kinds.w, t);
}

public float4 particleShapeCurve(uint curves, ParticleEmitterRecord e, float t)
{
    return curveRow(curves, e.kinds.w + kParticleCurveSamples, t);
}

// A point and a direction of the instance's space in the world.
public float3 instancePoint(ParticleInstanceRecord r, float3 p)
{
    const float4 h = float4(p, 1.0);
    return float3(dot(h, r.transform[0]), dot(h, r.transform[1]), dot(h, r.transform[2]));
}

public float3 instanceDirection(ParticleInstanceRecord r, float3 v)
{
    return float3(dot(v, r.transform[0].xyz), dot(v, r.transform[1].xyz), dot(v, r.transform[2].xyz));
}

// The particle's centre and velocity in the world.
public float3 particleWorld(ParticleEmitterRecord e, ParticleInstanceRecord r, ParticleRecord p)
{
    return (e.kinds.z & kParticleLocalSpace) != 0 ? instancePoint(r, p.position.xyz) : p.position.xyz;
}

public float3 particleVelocity(ParticleEmitterRecord e, ParticleInstanceRecord r, ParticleRecord p)
{
    return (e.kinds.z & kParticleLocalSpace) != 0 ? instanceDirection(r, p.velocity.xyz) : p.velocity.xyz;
}

// The sun's visibility at `world` from the map over the ground (ParticleFrame::shade): 1 without one.
public float particleSunVisibility(uint texture, uint channel, uint sampler, float4 shade, float3 world)
{
    if (texture == 0)
        return 1.0;
    uint w, h;
    g_textures2D[NonUniformResourceIndex(texture)].GetDimensions(w, h);
    const float2 texel = float2((world.x - shade.x) * shade.z, (world.z - shade.y) * shade.w) + 0.5;
    const float4 v = g_textures2D[NonUniformResourceIndex(texture)].SampleLevel(
        g_samplers[sampler], texel / float2(max(w, 1u), max(h, 1u)), 0.0);
    return channel == 0 ? v.r : channel == 1 ? v.g : channel == 2 ? v.b : v.a;
}
