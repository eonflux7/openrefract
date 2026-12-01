// rend-rewrite M5.9: the particles' compute passes (Particle/Particle.cpp). Each dispatch runs one
// workgroup per instance of a list the CPU wrote for the frame; its threads walk the instance's ring
// of the pool.
// - csUpdate ages each live particle, retires it at the end of its life, and moves it: gravity and
//   drag towards the wind times their curves, then collision with the instance's plane (bounce or
//   die), holding to that plane, and collision with the opaque depth of the last frame, reprojected
//   with that frame's camera (the surface and its normal rebuilt from three depth samples). A
//   particle in its instance's space (kParticleLocalSpace) only moves.
// - csEmit writes the frame's new particles in the ring, in spawn order, each from a hash of its
//   ordinal: a place in the emitter's shape and a direction in its cone (about the emitter's
//   direction, or out of the shape), along the instance's path over the frame (its transform eased
//   from the last frame's), aged by the part of the frame (or of a prewarm) since it was spawned and
//   moved by the forces over that age.
// - csKeys writes each live particle (each ribbon segment) in view as a quad record and a depth key
//   into the GPU scene's blended list (GpuScene.h, QuadTarget).
// - csMeshRows writes each live mesh particle as a row of the GPU scene's transient stream.
// Native (README, Rules).
import bindless;
import frame;
import particle;
import streamrecord;

[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Particle.cpp, SimPush.
struct SimPush
{
    uint pool;
    uint instances;
    uint emitters;
    uint curves;
    uint lists;
    uint listOffset;  // in words
    uint listCount;
    uint stats;       // the counts: alive, keys, overlay keys, mesh rows, mesh dropped
    uint constants;
    uint constantsOffset;
    uint depth;       // the last frame's depth; 0: none
    uint width;
    uint height;
    float dt;
    uint records;     // csKeys
    uint keys;
    uint values;
    uint countBuffer;
    uint countOffset;
    uint capacity;
    uint statsWord;
    uint streamInstances;  // csMeshRows
    uint streamFirstRow;
    uint streamCapacity;
    uint streamCountBuffer;
    uint streamCountOffset;
    uint shade;
    uint shadeChannel;
    uint sampler;
    uint pad0;
    uint pad1;
    uint pad2;
};
[[vk::push_constant]] ConstantBuffer<SimPush> push;

// Particle.cpp, SimConstants.
struct SimConstants
{
    float4 previousViewProjection[4];  // columns, y down
    float4 previousClipToWorld[4];
    float4 previousDepth;              // near, far, 1 for a perspective view
    float4 camera;                     // xyz, near
    float4 planes[6];
    float4 wind;                       // the wind's velocity
    float4 shade;                      // the visibility map's placement
    float4 passThrough[2];             // heights the depth collisions pass through (M5.11)
};

// Particle.h, kPassThroughTolerance.
static const float kPassThroughTolerance = 0.05;

static const uint kStatAlive = 0;
static const uint kStatMeshRows = 12;
static const uint kStatMeshDropped = 16;
static const float kTwoPi = 6.28318530718;

groupshared uint s_count;

SimConstants loadConstants()
{
    return g_buffers[push.constants].Load<SimConstants>(push.constantsOffset);
}

uint listEntry(uint group)
{
    return g_buffers[push.lists].Load((push.listOffset + group) * 4);
}

void storeParticle(uint slot, ParticleRecord p)
{
    g_rw[push.pool].Store<ParticleRecord>(slot * kParticleRecordBytes, p);
}

// Adds the group's count to stats word `word`: thread 0 starts it, every thread adds, thread 0
// writes it.
void beginCount(uint t)
{
    if (t == 0)
        s_count = 0;
    GroupMemoryBarrierWithGroupSync();
}

void endCount(uint t, uint word)
{
    GroupMemoryBarrierWithGroupSync();
    if (t == 0 && s_count > 0)
        g_rw[push.stats].InterlockedAdd(word, s_count);
}

float4 toClip(SimConstants c, float3 p)
{
    const float4 h = float4(p, 1.0);
    return float4(dot(h, c.previousViewProjection[0]), dot(h, c.previousViewProjection[1]),
                  dot(h, c.previousViewProjection[2]), dot(h, c.previousViewProjection[3]));
}

// The world point at pixel `pixel` of the last frame's depth.
float3 depthPoint(SimConstants c, int2 pixel)
{
    const int2 at = clamp(pixel, int2(0, 0), int2(int(push.width) - 1, int(push.height) - 1));
    const float d = g_textures2D[push.depth].Load(int3(at, 0)).r;
    const float2 ndc = (float2(at) + 0.5) / float2(push.width, push.height) * 2.0 - 1.0;
    const float4 h = float4(ndc, d, 1.0);
    const float4 w = float4(dot(h, c.previousClipToWorld[0]), dot(h, c.previousClipToWorld[1]),
                            dot(h, c.previousClipToWorld[2]), dot(h, c.previousClipToWorld[3]));
    return w.xyz / w.w;
}

// Bounces `v` off a surface of normal `n` (into which it moves), or keeps it.
float3 bounce(float3 v, float3 n, ParticleEmitterRecord e)
{
    const float vn = dot(v, n);
    if (vn >= 0.0)
        return v;
    const float3 along = v - n * vn;
    return along * (1.0 - e.collision.z) - n * (vn * e.collision.y);
}

// Collision with the opaque depth of the last frame: true when the particle touched it, with the
// surface's point and normal.
bool depthHit(SimConstants c, float3 p, float radius, float reach, out float3 surface, out float3 normal)
{
    surface = p;
    normal = float3(0.0, 1.0, 0.0);
    if (push.depth == 0 || c.previousDepth.z <= 0.0)
        return false;
    const float4 clip = toClip(c, p);
    if (clip.w <= c.previousDepth.x)
        return false;
    const float2 ndc = clip.xy / clip.w;
    if (any(abs(ndc) > 1.0))
        return false;
    const int2 pixel = int2((ndc * 0.5 + 0.5) * float2(push.width, push.height));
    const float d = g_textures2D[push.depth].Load(int3(pixel, 0)).r;
    if (d <= 0.0)
        return false;  // the far plane: nothing drawn there
    const float n = c.previousDepth.x, f = c.previousDepth.y;
    const float zs = n * f / ((f - n) * d + n);
    if (clip.w < zs - radius || clip.w > zs + reach)
        return false;
    surface = depthPoint(c, pixel);
    // A surface particles pass through (water, M5.11): no collision.
    for (uint i = 0; i < 8; ++i)
        if (abs(surface.y - c.passThrough[i / 4][i % 4]) < kPassThroughTolerance)
            return false;
    const float3 right = depthPoint(c, pixel + int2(2, 0)) - surface;
    const float3 down = depthPoint(c, pixel + int2(0, 2)) - surface;
    float3 nrm = cross(right, down);
    if (dot(nrm, nrm) < 1e-12)
        return false;
    nrm = normalize(nrm);
    // Towards the camera that saw it.
    const float3 eye = depthPoint(c, pixel) - c.camera.xyz;
    if (dot(nrm, eye) > 0.0)
        nrm = -nrm;
    normal = nrm;
    return true;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csUpdate(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    const uint t = local.x;
    beginCount(t);
    const uint index = listEntry(group.x);
    const ParticleInstanceRecord r = loadInstance(push.instances, index);
    const ParticleEmitterRecord e = loadEmitter(push.emitters, r.refs.x);
    const SimConstants c = loadConstants();
    const float dt = r.velocity.w;  // on the instance's clock
    const bool local = (e.kinds.z & kParticleLocalSpace) != 0;
    const bool hasPlane = (r.refs.y & kParticleInstancePlane) != 0;
    const float3 planeNormal = r.plane.xyz;
    uint alive = 0;
    for (uint i = t; i < r.ring.y; i += 64)
    {
        const uint slot = r.ring.x + i;
        ParticleRecord p = loadParticle(push.pool, slot);
        if (!particleAlive(p))
            continue;
        p.position.w += dt;
        if (p.position.w >= p.velocity.w)
        {
            p.velocity.w = 0.0;
            storeParticle(slot, p);
            continue;
        }
        const float life = particleLife(p);
        const float4 shape = particleShapeCurve(push.curves, e, life);
        const float3 air = local ? float3(0.0, 0.0, 0.0) : c.wind.xyz * e.collision.x;
        float3 v = applyForces(p.velocity.xyz, e, shape, air, dt);
        float3 pos = p.position.xyz + v * dt;
        p.shape.y += p.shape.z * shape.y * dt;
        const float radius = p.shape.x * shape.x * r.params.z * e.collision.w;
        bool dead = false;
        if (!local && hasPlane)
        {
            if ((e.kinds.z & kParticleCollidePlane) != 0)
            {
                const float above = dot(planeNormal, pos) + r.plane.w - radius;
                if (above < 0.0)
                {
                    dead = (e.kinds.z & kParticleCollideDie) != 0;
                    pos -= planeNormal * above;
                    v = bounce(v, planeNormal, e);
                }
            }
            if ((e.kinds.z & kParticleHoldToPlane) != 0)
            {
                pos -= planeNormal * (dot(planeNormal, pos) + r.plane.w);
                v -= planeNormal * dot(v, planeNormal);
            }
        }
        if (!local && !dead && (e.kinds.z & kParticleCollideDepth) != 0)
        {
            float3 surface, normal;
            if (depthHit(c, pos, radius, radius + length(v) * dt * 2.0 + 0.25, surface, normal))
            {
                dead = (e.kinds.z & kParticleCollideDie) != 0;
                if (dot(pos - surface, normal) < radius)
                    pos = surface + normal * radius;
                v = bounce(v, normal, e);
            }
        }
        if (dead)
            p.velocity.w = 0.0;
        p.position.xyz = pos;
        p.velocity.xyz = v;
        storeParticle(slot, p);
        alive += dead ? 0 : 1;
    }
    InterlockedAdd(s_count, alive);
    endCount(t, kStatAlive);
}

// The forces over `dt` seconds on velocity `v` at life share curves `shape` (size, spin, gravity,
// drag): gravity, then the drags towards the air's velocity `air`, the linear one exactly and the
// quadratic one by its exact solution along the relative velocity.
float3 applyForces(float3 v, ParticleEmitterRecord e, float4 shape, float3 air, float dt)
{
    v += e.forces.xyz * (shape.z * dt);
    float3 rel = (v - air) * exp(-e.forces.w * shape.w * dt);
    const float k = e.forces2.x * shape.w;
    if (k > 0.0)
        rel *= 1.0 / (1.0 + k * length(rel) * dt);
    return air + rel;
}

// An orthonormal basis about unit `n`.
void basis(float3 n, out float3 a, out float3 b)
{
    const float3 up = abs(n.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    a = normalize(cross(up, n));
    b = cross(n, a);
}

float3 lerpPoint(ParticleInstanceRecord r, float s, float3 p)
{
    const float4 h = float4(p, 1.0);
    return float3(dot(h, lerp(r.previous[0], r.transform[0], s)), dot(h, lerp(r.previous[1], r.transform[1], s)),
                  dot(h, lerp(r.previous[2], r.transform[2], s)));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csEmit(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    const uint index = listEntry(group.x);
    const ParticleInstanceRecord r = loadInstance(push.instances, index);
    const ParticleEmitterRecord e = loadEmitter(push.emitters, r.refs.x);
    const SimConstants c = loadConstants();
    const uint count = r.ring.w;
    const bool localSpace = (e.kinds.z & kParticleLocalSpace) != 0;
    const float3 air = localSpace ? float3(0.0, 0.0, 0.0) : c.wind.xyz * e.collision.x;
    if (local.x == 0)
        g_rw[push.stats].InterlockedAdd(kStatAlive, count);
    for (uint k = local.x; k < count; k += 64)
    {
        const uint ordinal = r.ring.z + k;
        const uint seed = particleSeed(r.refs.z, ordinal);
        // Along the frame's path: the first new particle nearest the last frame's place.
        const float along = (float(k) + 0.5) / float(count);
        const float age = (1.0 - along) * r.spawn.z;

        // A place in the shape, in the emitter's space.
        float3 at = float3(0.0, 0.0, 0.0);
        const float u0 = particleRandom(seed, 0), u1 = particleRandom(seed, 1), u2 = particleRandom(seed, 2);
        float3 out = e.direction.xyz;  // the shape's outward direction there
        if (e.kinds.x == kParticleShapeSphere)
        {
            const float z = u0 * 2.0 - 1.0, phi = u1 * kTwoPi;
            const float s = sqrt(max(1.0 - z * z, 0.0));
            at = float3(s * cos(phi), z, s * sin(phi)) * (e.extent.xyz * pow(u2, 1.0 / 3.0));
            out = at;
        }
        else if (e.kinds.x == kParticleShapeBox)
        {
            at = (float3(u0, u1, u2) * 2.0 - 1.0) * e.extent.xyz;
            out = at;
        }
        else if (e.kinds.x == kParticleShapeDisc)
        {
            const float inner = min(e.shape2.x, e.extent.x);
            const float rr = sqrt(lerp(inner * inner, e.extent.x * e.extent.x, u0));
            const float phi = (u1 - 0.5) * e.shape2.y;
            at = float3(rr * sin(phi), (u2 * 2.0 - 1.0) * e.extent.y, rr * cos(phi));
            out = float3(at.x, 0.0, at.z);
        }
        float3 axis = e.direction.xyz;
        if ((e.kinds.z & kParticleOutward) != 0 && dot(out, out) > 1e-12)
            axis = normalize(out);
        // A direction in the cone (uniform over its cap).
        const float cosTheta = lerp(1.0, e.direction.w, particleRandom(seed, 3));
        const float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
        const float phi = particleRandom(seed, 4) * kTwoPi;
        float3 a, b;
        basis(axis, a, b);
        const float3 dir = axis * cosTheta + (a * cos(phi) + b * sin(phi)) * sinTheta;
        const float speed = lerp(e.speedLife.x, e.speedLife.y, particleRandom(seed, 5)) * r.params.y *
                            lerp(r.spawn.x, r.spawn.y, along);

        float3 pos, vel;
        if (localSpace)
        {
            pos = at;
            vel = dir * speed;
        }
        else
        {
            pos = lerpPoint(r, along, at);
            const float3 worldDir = instanceDirection(r, dir);
            vel = (dot(worldDir, worldDir) > 0.0 ? normalize(worldDir) : dir) * speed + r.velocity.xyz * e.extent.w;
        }
        // Moved over its age by the forces, in steps of at most a sixtieth of a second (16 at most);
        // no collisions until its first update.
        const float life = lerp(e.speedLife.z, e.speedLife.w, particleRandom(seed, 6));
        const uint steps = clamp(uint(ceil(age * 60.0)), 1u, 16u);
        const float h = age / float(steps);
        for (uint s = 0; s < steps; ++s)
        {
            const float4 shape = particleShapeCurve(push.curves, e, saturate((float(s) + 0.5) * h / life));
            const float3 next = applyForces(vel, e, shape, air, h);
            pos += (vel + next) * (0.5 * h);
            vel = next;
        }
        ParticleRecord p;
        p.position = float4(pos, age);
        p.velocity = float4(vel, life);
        const float spin = lerp(e.spin.x, e.spin.y, particleRandom(seed, 9));
        p.shape = float4(lerp(e.sizeRotation.x, e.sizeRotation.y, particleRandom(seed, 7)),
                         lerp(e.sizeRotation.z, e.sizeRotation.w, particleRandom(seed, 8)) + spin * age, spin,
                         asfloat(ordinal));
        p.colour = lerp(e.colourA, e.colourB, particleRandom(seed, 10));
        storeParticle(particleSlot(r, ordinal), p);
    }
}

// Whether a sphere is inside the view's planes.
bool inView(SimConstants c, float3 centre, float radius)
{
    for (uint i = 0; i < 6; ++i)
        if (dot(centre, c.planes[i].xyz) + c.planes[i].w < -radius)
            return false;
    return true;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csKeys(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    const uint t = local.x;
    beginCount(t);
    const uint index = listEntry(group.x);
    const ParticleInstanceRecord r = loadInstance(push.instances, index);
    const ParticleEmitterRecord e = loadEmitter(push.emitters, r.refs.x);
    const SimConstants c = loadConstants();
    const bool ribbon = e.kinds.y == kParticleDrawRibbon;
    uint written = 0;
    for (uint i = t; i < r.ring.y; i += 64)
    {
        const uint slot = r.ring.x + i;
        const ParticleRecord p = loadParticle(push.pool, slot);
        if (!particleAlive(p))
            continue;
        const float size = p.shape.x * particleShapeCurve(push.curves, e, particleLife(p)).x * r.params.z;
        float3 centre = particleWorld(e, r, p);
        float radius = 0.5 * size;
        if (ribbon)
        {
            // A segment to the next particle in spawn order, while it lives.
            const ParticleRecord q = loadParticle(push.pool, particleSlot(r, particleOrdinal(p) + 1));
            if (!particleAlive(q) || particleOrdinal(q) != particleOrdinal(p) + 1)
                continue;
            const float3 next = particleWorld(e, r, q);
            const float qSize = q.shape.x * particleShapeCurve(push.curves, e, particleLife(q)).x * r.params.z;
            radius = 0.5 * (length(next - centre) + max(size, qSize));
            centre = 0.5 * (centre + next);
        }
        else if (e.kinds.y == kParticleDrawVelocity)
            radius = (0.5 + length(e.frames.zw)) * (size + length(particleVelocity(e, r, p)) * e.spin.z);
        else
            radius = (0.70710678 + length(e.frames.zw)) * size;  // a turned square's corners, off its pivot
        if (!inView(c, centre, radius))
            continue;
        uint place;
        g_rw[push.countBuffer].InterlockedAdd(push.countOffset, 1u, place);
        if (place >= push.capacity)
        {
            g_rw[push.countBuffer].InterlockedAdd(push.countOffset + 4, 1u);
            continue;
        }
        g_rw[push.records].Store4(place * 16, uint4(kParticleQuad | index, slot, 0, 0));
        g_rw[push.keys].Store(place * 4, ~asuint(length(centre - c.camera.xyz)));
        g_rw[push.values].Store(place * 4, place);
        ++written;
    }
    InterlockedAdd(s_count, written);
    endCount(t, push.statsWord);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csMeshRows(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    const uint t = local.x;
    beginCount(t);
    const uint index = listEntry(group.x);
    const ParticleInstanceRecord r = loadInstance(push.instances, index);
    const ParticleEmitterRecord e = loadEmitter(push.emitters, r.refs.x);
    const SimConstants c = loadConstants();
    const float meshRadius = asfloat(e.mesh.z);
    uint written = 0;
    for (uint i = t; i < r.ring.y; i += 64)
    {
        const uint slot = r.ring.x + i;
        const ParticleRecord p = loadParticle(push.pool, slot);
        if (!particleAlive(p))
            continue;
        uint row;
        g_rw[push.streamCountBuffer].InterlockedAdd(push.streamCountOffset, 1u, row);
        if (row >= push.streamCapacity)
        {
            g_rw[push.stats].InterlockedAdd(kStatMeshDropped, 1u);
            continue;
        }
        const float life = particleLife(p);
        const float4 colour = particleColourCurve(push.curves, e, life) * p.colour;
        const float scale = p.shape.x * particleShapeCurve(push.curves, e, life).x * r.params.z;
        // Turned by its rotation about an axis of its own.
        const uint seed = particleSeed(r.refs.z, particleOrdinal(p));
        const float z = particleRandom(seed, 11) * 2.0 - 1.0, phi = particleRandom(seed, 12) * kTwoPi;
        const float s = sqrt(max(1.0 - z * z, 0.0));
        const float3 axis = float3(s * cos(phi), z, s * sin(phi));
        const float ca = cos(p.shape.y), sa = sin(p.shape.y), ic = 1.0 - ca;
        const float3x3 rot = float3x3(
            ca + axis.x * axis.x * ic, axis.x * axis.y * ic - axis.z * sa, axis.x * axis.z * ic + axis.y * sa,
            axis.y * axis.x * ic + axis.z * sa, ca + axis.y * axis.y * ic, axis.y * axis.z * ic - axis.x * sa,
            axis.z * axis.x * ic - axis.y * sa, axis.z * axis.y * ic + axis.x * sa, ca + axis.z * axis.z * ic);
        const float3 world = particleWorld(e, r, p);
        const float3 before = world - particleVelocity(e, r, p) * push.dt;
        float4 transform[3], previous[3];
        for (uint j = 0; j < 3; ++j)
        {
            const float3 row3 = rot[j] * scale;
            transform[j] = float4(row3, world[j]);
            previous[j] = float4(row3, before[j]);
        }
        StreamInstance si = streamInstance(e.mesh.x, e.mesh.y, transform, previous,
                                           float4(meshRadius * scale, 0.0, 0.0, 0.0));
        si.opacity = saturate(colour.a * r.params.x);
        si.tint = min(colour.rgb, float3(1.0, 1.0, 1.0));
        si.sunVisibility = particleSunVisibility(push.shade, push.shadeChannel, push.sampler, c.shade, world);
        storeStreamInstance(g_rw[push.streamInstances], push.streamFirstRow + row, si);
        ++written;
    }
    InterlockedAdd(s_count, written);
    endCount(t, kStatMeshRows);
}
