// rend-rewrite M3.9, M5.2: the GPU scene's culling pass (GpuScene/GpuScene.cpp, cull).
//
// One thread per row of the instance table; rows without kFlagCulled (free slots, hidden and
// overlay instances) do nothing. A transient stream's rows (kFlagStream, GpuScene.h) are culled by a
// dispatch of their own over the stream's count, and skipped by the one over the registered rows. It tests the instance's box against the view's six planes and its
// sphere against its cull size (GpuScene.h, Cull), which gives its fade; picks the coarsest level of
// detail whose error projects below the pixel threshold, and inside the crossfade band the next
// coarser one too with its weight; and writes one draw per part, with the dither window the draw
// keeps (meshscene.slang, meshDithered). An opaque part's draw is an indexed indirect draw appended
// to its bin, the run of draws that share a pipeline and an index buffer: a bin's draw count is the
// first word of its run in the count buffer, and its space is kept by the CPU with the scene's
// changes, at least the most draws its instances can write, so no draw is lost. A blended part's
// (a blended material's, or any part of an instance whose opacity is below 1) is a draw record and a
// depth key in the blended list, which sort.slang sorts back to front for the one blended pipeline
// (blended.slang). Since M5.8 it sets each drawn row's visibility bit, which the CPU reads back
// (gpuscene::wasVisible). Since M6.5 it also runs for depth views (GpuScene.h, DepthView): their own
// planes, with the range, the fade and the levels still measured from the camera, only the
// instances that cast shadows when the view asks, and no blended draws or parts that are not drawn
// into depth views. Since M6.7 the camera's view draws an instance no listed local light reaches
// (lightreach.slang) into its bins' unlit twins, whose pipelines leave the light walk out. The
// records it reads must match GpuScene.cpp. Native (README, Rules).
import lightreach;

// The bindless table's buffer binding (bindless.slang), declared writable: this pass writes the
// draws, the draw records and the counts.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

struct CullPush
{
    uint constantsBuffer;  // CullConstants, from byte constantsOffset
    uint constantsOffset;
    uint instanceCount;    // rows from firstRow: the instance table's, or a stream's capacity
    uint firstRow;
    uint streamCounts;     // a stream's dispatch: the buffer of its count; 0 for the registered rows
    uint binBuffer;        // per bin: its first draw, its space, its unlit twin (kNoBin: none)
    uint streamCountOffset;
    uint meshBuffer;       // the scene's tables
    uint partBuffer;
    uint instanceBuffer;
    uint variantBuffer;
    uint levelBuffer;
    uint commandBuffer;    // the draws (20 bytes each), the draw records (16 bytes each), the counts
    uint drawBuffer;
    uint countBuffer;
    uint statsOffset;      // byte offset of the statistics in the count buffer
    uint blendedRecords;   // the blended list: draw records (16 bytes), keys and values (4 bytes)
    uint blendedKeys;
    uint blendedValues;
    uint blendedCapacity;
    // Byte offset in the count buffer of the visibility bits (M5.8): bit i of word i / 32 is set
    // for row i when it draws in the view; 0 for a stream's dispatch, which writes none.
    uint visibilityOffset;
    // The frame's listed local lights (M6.7, Scene.h LightReach); none for a depth view.
    LightReach lights;
};
[[vk::push_constant]] ConstantBuffer<CullPush> push;

struct CullConstants
{
    float4 planes[6];  // world space; a point p is inside where dot(p, xyz) + w >= 0 for all six
    float4 camera;     // xyz: the camera's position; w: the near plane's distance
    float4 lod;        // x: pixels per unit of error at distance 1; y: 1 for a perspective view;
                       // z: the largest projected error drawn; w: the crossfade band
    float4 view;       // x: the zoom; y: the range (0: none); z: the minimum radius on screen, pixels
    float4 depth;      // a depth view's (M6.5): x 1 for one; y its size scale; z 1 for casters only
};

struct VariantRecord
{
    uint firstPart;  // rows of the part table
    uint partCount;
    uint firstLevel;  // rows of the level table
    uint levelCount;
    float4 boundsMin;
    float4 boundsMax;
};

struct LevelRecord
{
    uint firstPart;
    uint partCount;
    float error;
    uint pad;
};

static const uint kInstanceBytes = 240;
// The instance's world bounds (GpuScene.cpp, InstanceRecord), w of the first 1 when they are set;
// its cull (radius, size, keep distance, fade band); its flags.
static const uint kInstanceBoundsOffset = 176;
static const uint kInstanceCullOffset = 208;
static const uint kInstanceFlagsOffset = 224;
static const uint kFlagCulled = 1;
static const uint kFlagCastsShadow = 2;
static const uint kFlagStream = 8;
static const uint kFlagByPixels = 64;
static const uint kMeshBytes = 272;  // meshscene.slang
static const uint kPartBytes = 32;
static const uint kDrawRecordBytes = 16;
static const uint kBinBytes = 16;  // GpuScene.cpp, BinRecord
static const uint kNoBin = 0xFFFFFFFF;
static const uint kNoBlended = 0xFFFFFFFF;
static const uint kPartBlended = 1;  // PartRecord::flags
static const uint kPartNoDepth = 8;  // not drawn into depth views (M6.5)
// The instance's opacity (InstanceRecord).
static const uint kInstanceOpacityOffset = 116;

// The statistics, as words from statsOffset.
static const uint kStatVisible = 0;
static const uint kStatDraws = 4;
static const uint kStatLevelDraws = 8;
static const uint kStatTriangles = 12;
static const uint kStatFading = 16;
static const uint kStatCrossfades = 20;
static const uint kStatBlended = 24;  // also the blended list's length, which the sort reads
static const uint kStatBlendedDropped = 28;

void add(uint buffer, uint address, uint value)
{
    uint ignored;
    g_rw[buffer].InterlockedAdd(address, value, ignored);
}

// The fade of an instance at squared distance `d2` against the threshold `t`, with `band` of it on
// either side (GpuScene.h, Cull): 1 drawn fully, 0 culled.
float thresholdFade(float d2, float t, float band)
{
    if (band <= 0.0)
        return d2 <= t ? 1.0 : 0.0;
    return saturate(((1.0 + band) * t - d2) / (2.0 * band * t));
}

// The instance's fade by its size on screen (GpuScene.h, Cull): 1 drawn fully, 0 culled.
float cullFade(CullConstants c, float3 centre, float4 cull, bool byPixels)
{
    const float radius = cull.x;
    const float size = cull.y;
    const float keep = cull.z;
    const float band = cull.w;
    const float3 d = centre - c.camera.xyz;
    const float d2 = max(dot(d, d) - radius * radius, 0.0);
    if (c.view.y > 0.0 && d2 > (radius + c.view.y) * (radius + c.view.y))
        return 0.0;
    if (c.lod.y <= 0.0)
        return 1.0;
    const float viewScale = c.depth.x > 0.0 ? c.depth.y : 1.0;
    float fade = 1.0;
    if (size > 0.0)
    {
        const float zoom = c.view.x;
        const float scaled = size * viewScale;
        fade = thresholdFade(d2, max(radius * radius * zoom / (scaled * scaled), zoom * keep * keep), band);
    }
    if (byPixels && c.view.z > 0.0)
    {
        const float reach = radius * c.lod.x / (c.view.z * viewScale);
        fade = min(fade, thresholdFade(d2, reach * reach, band));
    }
    return fade;
}

// Appends the draws of `partCount` parts from `firstPart`, keeping dither values in [lo, hi): to
// the blended list with `key` when the instance is `blended` or the part is, else to their bins, or
// to the bins' unlit twins where they have them when `unlit` (no listed light reaches the instance).
// In a depth view (`depthView`) only the parts drawn there, into their bins. Returns the opaque draws
// and adds their triangles.
uint appendDraws(uint instance, uint firstPart, uint partCount, float lo, float hi, bool blended, uint key,
                 bool depthView, bool unlit, inout uint triangles)
{
    uint draws = 0;
    for (uint p = firstPart; p < firstPart + partCount; ++p)
    {
        // From byte 8 of the part record: first index, index count, vertex offset, bin; then the
        // blended function and the flags.
        const uint4 part = g_rw[push.partBuffer].Load4(p * kPartBytes + 8);
        const uint2 extra = g_rw[push.partBuffer].Load2(p * kPartBytes + 24);
        if (part.y == 0)
            continue;
        if (depthView && (blended || (extra.y & kPartNoDepth) != 0))
            continue;
        if (blended || (extra.y & kPartBlended) != 0)
        {
            if (extra.x == kNoBlended)
                continue;
            uint slot;
            g_rw[push.countBuffer].InterlockedAdd(push.statsOffset + kStatBlended, 1, slot);
            if (slot >= push.blendedCapacity)
            {
                add(push.countBuffer, push.statsOffset + kStatBlendedDropped, 1);
                continue;
            }
            g_rw[push.blendedRecords].Store4(slot * kDrawRecordBytes, uint4(instance, p, asuint(lo), asuint(hi)));
            g_rw[push.blendedKeys].Store(slot * 4, key);
            g_rw[push.blendedValues].Store(slot * 4, slot);
            continue;
        }
        uint bin = part.w;
        if (bin == kNoBin)
            continue;
        uint3 range = g_rw[push.binBuffer].Load3(bin * kBinBytes);  // first draw, space, unlit twin
        if (unlit && range.z != kNoBin)
        {
            bin = range.z;
            range = g_rw[push.binBuffer].Load3(bin * kBinBytes);
        }
        uint slot;
        g_rw[push.countBuffer].InterlockedAdd(bin * 4, 1, slot);
        if (slot >= range.y)
            continue;  // unreachable while the CPU keeps each bin's space
        const uint draw = range.x + slot;
        const uint cmd = draw * 20;
        // The first index of the part's geometry (M5.12: a mesh may have several), from its row of
        // the mesh table: the part record's first word.
        const uint indexBase = g_rw[push.meshBuffer].Load(g_rw[push.partBuffer].Load(p * kPartBytes) * kMeshBytes + 8);
        g_rw[push.commandBuffer].Store4(cmd, uint4(part.y, 1, indexBase + part.x, part.z));
        g_rw[push.commandBuffer].Store(cmd + 16, draw);
        g_rw[push.drawBuffer].Store4(draw * kDrawRecordBytes, uint4(instance, p, asuint(lo), asuint(hi)));
        ++draws;
        triangles += part.y / 3;
    }
    return draws;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csMain(uint3 id: SV_DispatchThreadID)
{
    uint count = push.instanceCount;
    if (push.streamCounts != 0)
        count = min(count, g_rw[push.streamCounts].Load(push.streamCountOffset));
    if (id.x >= count)
        return;
    const uint instance = push.firstRow + id.x;
    const uint at = instance * kInstanceBytes;
    const uint flags = g_rw[push.instanceBuffer].Load(at + kInstanceFlagsOffset);
    if ((flags & kFlagCulled) == 0 || ((flags & kFlagStream) != 0) != (push.streamCounts != 0))
        return;
    const CullConstants c = g_rw[push.constantsBuffer].Load<CullConstants>(push.constantsOffset);
    const bool depthView = c.depth.x > 0.0;
    if (depthView && c.depth.z > 0.0 && (flags & kFlagCastsShadow) == 0)
        return;

    float4 column[3];
    column[0] = asfloat(g_rw[push.instanceBuffer].Load4(at));
    column[1] = asfloat(g_rw[push.instanceBuffer].Load4(at + 16));
    column[2] = asfloat(g_rw[push.instanceBuffer].Load4(at + 32));
    const uint2 meshVariant = g_rw[push.instanceBuffer].Load2(at + 96);
    const uint4 meshHeader = g_rw[push.meshBuffer].Load4(meshVariant.x * kMeshBytes);  // y: first variant
    const VariantRecord v = g_rw[push.variantBuffer].Load<VariantRecord>((meshHeader.y + meshVariant.y) * 48);

    // The box in the world: the instance's world bounds when it has them, else the variant's box
    // with its centre placed and its half extents through the absolute matrix (a box around the
    // placed box).
    const float4 worldMin = asfloat(g_rw[push.instanceBuffer].Load4(at + kInstanceBoundsOffset));
    const float4 worldMax = asfloat(g_rw[push.instanceBuffer].Load4(at + kInstanceBoundsOffset + 16));
    float3 world, reach;
    if (worldMin.w != 0.0)
    {
        world = 0.5 * (worldMin.xyz + worldMax.xyz);
        reach = 0.5 * (worldMax.xyz - worldMin.xyz);
    }
    else
    {
        const float3 centre = 0.5 * (v.boundsMin.xyz + v.boundsMax.xyz);
        const float3 extent = 0.5 * (v.boundsMax.xyz - v.boundsMin.xyz);
        const float4 local = float4(centre, 1.0);
        world = float3(dot(local, column[0]), dot(local, column[1]), dot(local, column[2]));
        reach = float3(dot(abs(column[0].xyz), extent), dot(abs(column[1].xyz), extent), dot(abs(column[2].xyz), extent));
    }
    for (uint i = 0; i < 6; ++i)
    {
        const float4 plane = c.planes[i];
        if (dot(plane.xyz, world) + plane.w + dot(abs(plane.xyz), reach) < 0.0)
            return;
    }
    const float4 cull = asfloat(g_rw[push.instanceBuffer].Load4(at + kInstanceCullOffset));
    const float fade = cullFade(c, float3(column[0].w, column[1].w, column[2].w), cull, (flags & kFlagByPixels) != 0);
    if (fade <= 0.0)
        return;
    add(push.countBuffer, push.statsOffset + kStatVisible, 1);
    if (push.visibilityOffset != 0)
    {
        uint ignored;
        g_rw[push.countBuffer].InterlockedOr(push.visibilityOffset + (instance / 32) * 4, 1u << (instance % 32), ignored);
    }
    if (fade < 1.0)
        add(push.countBuffer, push.statsOffset + kStatFading, 1);

    // The level: the scale is the longest of the transform's axes, the distance that of the
    // bounding sphere's nearest point (the near plane at least). The coarsest level whose error
    // projects within the threshold is drawn; when the next coarser one's error is within the band
    // above it, that one is drawn too, its weight rising from 0 at the band's top to 1 at the
    // threshold, and the two share the fade's dither window.
    uint firstPart = v.firstPart;
    uint partCount = v.partCount;
    bool level = false;
    uint nextFirst = 0;
    uint nextCount = 0;
    float nextWeight = 0.0;
    if (v.levelCount > 0 && c.lod.x > 0.0)
    {
        const float3 axis0 = float3(column[0].x, column[1].x, column[2].x);
        const float3 axis1 = float3(column[0].y, column[1].y, column[2].y);
        const float3 axis2 = float3(column[0].z, column[1].z, column[2].z);
        const float scale = max(length(axis0), max(length(axis1), length(axis2)));
        float distance = 1.0;
        if (c.lod.y > 0.0)
            distance = max(length(world - c.camera.xyz) - length(reach), c.camera.w);
        const float pixelsPerError = c.lod.x * scale / distance;
        for (uint l = 0; l < v.levelCount; ++l)
        {
            const LevelRecord r = g_rw[push.levelBuffer].Load<LevelRecord>((v.firstLevel + l) * 16);
            const float pixels = r.error * pixelsPerError;
            if (pixels > c.lod.z)
            {
                const float top = c.lod.z * (1.0 + c.lod.w);
                if (pixels < top && c.lod.w > 0.0)
                {
                    nextFirst = r.firstPart;
                    nextCount = r.partCount;
                    nextWeight = (top - pixels) / (c.lod.z * c.lod.w);
                }
                break;
            }
            firstPart = r.firstPart;
            partCount = r.partCount;
            level = true;
        }
    }

    // A blended draw's key: the distance of the instance's origin, larger first (back to front).
    const float opacity = asfloat(g_rw[push.instanceBuffer].Load(at + kInstanceOpacityOffset));
    const bool blended = opacity < 1.0;
    const float3 origin = float3(column[0].w, column[1].w, column[2].w);
    const uint key = ~asuint(length(origin - c.camera.xyz));

    // The camera's view draws the instance without the local lights when none of them reaches its box.
    const bool unlit = !depthView && !lightReaches(push.lights, c.camera.xyz, world, reach);

    uint triangles = 0;
    const float split = fade * (1.0 - nextWeight);
    uint draws = appendDraws(instance, firstPart, partCount, 0.0, split, blended, key, depthView, unlit, triangles);
    uint levelDraws = level ? draws : 0;
    if (nextCount > 0)
    {
        const uint next = appendDraws(instance, nextFirst, nextCount, split, fade, blended, key, depthView, unlit, triangles);
        draws += next;
        levelDraws += next;
        add(push.countBuffer, push.statsOffset + kStatCrossfades, 1);
    }
    if (draws > 0)
    {
        add(push.countBuffer, push.statsOffset + kStatDraws, draws);
        add(push.countBuffer, push.statsOffset + kStatTriangles, triangles);
        if (levelDraws > 0)
            add(push.countBuffer, push.statsOffset + kStatLevelDraws, levelDraws);
    }
}

// The local views' culling pass (M6.7, GpuScene.h: setLocalViews): one thread per registered row,
// for every light and face of the frame. A world instance that casts shadows is tested against each
// light's sphere (left out when the light excludes it), takes its level from its distance to the
// light with the light's pixel scale, without fades or a crossfade, and against each of the light's
// faces: the face's mode (settled casters, movers, or all) and its frustum. Each part's draw carries
// the face, in the face's atlas's run of the bins, kLocalSpace times the camera's space.
struct LocalPush
{
    uint constantsBuffer;  // the lights (LocalCullLight) from constantsOffset, the faces from facesOffset
    uint constantsOffset;
    uint lightCount;
    uint instanceCount;
    uint binBuffer;
    uint meshBuffer;
    uint partBuffer;
    uint instanceBuffer;
    uint variantBuffer;
    uint levelBuffer;
    uint commandBuffer;
    uint drawBuffer;
    uint countBuffer;
    uint binCount;
    uint space;          // one atlas's draws
    uint droppedOffset;  // the draws dropped for want of space
    uint facesOffset;
    float levelPixels;
    uint pad0;
    uint pad1;
};

struct LocalCullLight
{
    float4 position;  // xyz, the range
    float4 params;    // x: pixels per metre of error at distance 1; y: the nearest distance for the level
    uint4 faces;      // x: the first face, y: the count
    uint4 excluded;   // instance rows; ~0 none
};

struct LocalCullFace
{
    float4 planes[6];
    uint4 mode;  // x: the atlas, y: the mode (GpuScene.h, LocalMode)
};

static const uint kLocalSpace = 8;  // GpuScene.cpp
static const uint kFlagSettled = 32;
static const uint kLocalModeSettled = 0;
static const uint kLocalModeMovers = 1;

// Appends the draws of `partCount` parts from `firstPart` for face `face` into atlas `target`'s run.
void appendLocalDraws(LocalPush lp, uint instance, uint firstPart, uint partCount, uint face, uint target)
{
    for (uint p = firstPart; p < firstPart + partCount; ++p)
    {
        const uint4 part = g_rw[lp.partBuffer].Load4(p * kPartBytes + 8);
        const uint2 extra = g_rw[lp.partBuffer].Load2(p * kPartBytes + 24);
        if (part.y == 0 || (extra.y & (kPartNoDepth | kPartBlended)) != 0 || part.w == kNoBin)
            continue;
        const uint bin = part.w;
        const uint2 range = g_rw[lp.binBuffer].Load2(bin * kBinBytes);  // first draw, space
        uint slot;
        g_rw[lp.countBuffer].InterlockedAdd((target * lp.binCount + bin) * 4, 1, slot);
        if (slot >= range.y * kLocalSpace)
        {
            add(lp.countBuffer, lp.droppedOffset, 1);
            continue;
        }
        const uint draw = target * lp.space + range.x * kLocalSpace + slot;
        const uint cmd = draw * 20;
        const uint indexBase = g_rw[lp.meshBuffer].Load(g_rw[lp.partBuffer].Load(p * kPartBytes) * kMeshBytes + 8);
        g_rw[lp.commandBuffer].Store4(cmd, uint4(part.y, 1, indexBase + part.x, part.z));
        g_rw[lp.commandBuffer].Store(cmd + 16, draw);
        g_rw[lp.drawBuffer].Store4(draw * kDrawRecordBytes, uint4(instance, p, face, 0));
    }
}

[[vk::push_constant]] ConstantBuffer<LocalPush> localPush;

[shader("compute")]
[numthreads(64, 1, 1)]
void csLocal(uint3 id: SV_DispatchThreadID)
{
    const LocalPush lp = localPush;
    if (id.x >= lp.instanceCount)
        return;
    const uint instance = id.x;
    const uint at = instance * kInstanceBytes;
    const uint flags = g_rw[lp.instanceBuffer].Load(at + kInstanceFlagsOffset);
    if ((flags & kFlagCulled) == 0 || (flags & kFlagStream) != 0 || (flags & kFlagCastsShadow) == 0)
        return;
    if (asfloat(g_rw[lp.instanceBuffer].Load(at + kInstanceOpacityOffset)) < 1.0)
        return;
    const bool settled = (flags & kFlagSettled) != 0;

    float4 column[3];
    column[0] = asfloat(g_rw[lp.instanceBuffer].Load4(at));
    column[1] = asfloat(g_rw[lp.instanceBuffer].Load4(at + 16));
    column[2] = asfloat(g_rw[lp.instanceBuffer].Load4(at + 32));
    const uint2 meshVariant = g_rw[lp.instanceBuffer].Load2(at + 96);
    const uint4 meshHeader = g_rw[lp.meshBuffer].Load4(meshVariant.x * kMeshBytes);
    const VariantRecord v = g_rw[lp.variantBuffer].Load<VariantRecord>((meshHeader.y + meshVariant.y) * 48);
    const float4 worldMin = asfloat(g_rw[lp.instanceBuffer].Load4(at + kInstanceBoundsOffset));
    const float4 worldMax = asfloat(g_rw[lp.instanceBuffer].Load4(at + kInstanceBoundsOffset + 16));
    float3 world, reach;
    if (worldMin.w != 0.0)
    {
        world = 0.5 * (worldMin.xyz + worldMax.xyz);
        reach = 0.5 * (worldMax.xyz - worldMin.xyz);
    }
    else
    {
        const float3 centre = 0.5 * (v.boundsMin.xyz + v.boundsMax.xyz);
        const float3 extent = 0.5 * (v.boundsMax.xyz - v.boundsMin.xyz);
        const float4 local = float4(centre, 1.0);
        world = float3(dot(local, column[0]), dot(local, column[1]), dot(local, column[2]));
        reach = float3(dot(abs(column[0].xyz), extent), dot(abs(column[1].xyz), extent), dot(abs(column[2].xyz), extent));
    }
    const float3 axis0 = float3(column[0].x, column[1].x, column[2].x);
    const float3 axis1 = float3(column[0].y, column[1].y, column[2].y);
    const float3 axis2 = float3(column[0].z, column[1].z, column[2].z);
    const float scale = max(length(axis0), max(length(axis1), length(axis2)));

    for (uint li = 0; li < lp.lightCount; ++li)
    {
        const LocalCullLight l = g_rw[lp.constantsBuffer].Load<LocalCullLight>(lp.constantsOffset + li * 64);
        // The box against the light's sphere.
        const float3 outside = max(abs(l.position.xyz - world) - reach, 0.0);
        if (dot(outside, outside) > l.position.w * l.position.w)
            continue;
        if (any(l.excluded == instance))
            continue;
        // The level: the coarsest whose error projects within the threshold from the light.
        uint firstPart = v.firstPart;
        uint partCount = v.partCount;
        if (v.levelCount > 0 && l.params.x > 0.0)
        {
            const float distance = max(length(world - l.position.xyz) - length(reach), l.params.y);
            const float pixelsPerError = l.params.x * scale / distance;
            for (uint k = 0; k < v.levelCount; ++k)
            {
                const LevelRecord r = g_rw[lp.levelBuffer].Load<LevelRecord>((v.firstLevel + k) * 16);
                if (r.error * pixelsPerError > lp.levelPixels)
                    break;
                firstPart = r.firstPart;
                partCount = r.partCount;
            }
        }
        for (uint f = l.faces.x; f < l.faces.x + l.faces.y; ++f)
        {
            const LocalCullFace face = g_rw[lp.constantsBuffer].Load<LocalCullFace>(lp.facesOffset + f * 112);
            if ((face.mode.y == kLocalModeSettled && !settled) || (face.mode.y == kLocalModeMovers && settled))
                continue;
            bool inside = true;
            for (uint i = 0; i < 6; ++i)
            {
                const float4 plane = face.planes[i];
                if (dot(plane.xyz, world) + plane.w + dot(abs(plane.xyz), reach) < 0.0)
                {
                    inside = false;
                    break;
                }
            }
            if (inside)
                appendLocalDraws(lp, instance, firstPart, partCount, f, face.mode.x);
        }
    }
}
