// rend-rewrite M4.4: the ground's selection per view (Ground/Ground.cpp, csSelect) and its debug
// view (BF2_REND_VK_GROUND_DEBUG). The rules match Ground.cpp's CPU selection, which the check
// compares with. Native (README, Rules).
import bindless;
import frame;
import ground;
import heightfield;
import lightreach;

// The bindless table's buffer binding (bindless.slang), declared writable for the node list.
[[vk::binding(5, 0)]] RWByteAddressBuffer g_rw[];

// Ground.cpp, SelectPush.
struct SelectPush
{
    uint viewBuffer;  // GroundView (Ground/Blocks.h), from byte viewOffset
    uint viewOffset;
    uint nodes;       // the node table
    uint list;        // the view's node list, its header already written
    // The frame's listed local lights (M6.7, Scene.h LightReach): a node none of them reaches goes to
    // its kind's unlit list. None for a depth view, whose lists are all drawn alike.
    LightReach lights;
};

// Ground.cpp, DebugPush.
struct DebugPush
{
    uint frameBuffer;  // the frame constants (frame.slang, loadFrame)
    uint frameOffset;
    uint table;        // the heightfield's region table
    uint nodes;
    uint list;
    uint capacity;     // items of each kind the list holds
    uint kind;         // the list of items to draw (Ground/Blocks.h, kGroundLists)
    float lift;        // metres the outlines are drawn above the ground
};

[[vk::push_constant]] ConstantBuffer<SelectPush> selectPush;
[[vk::push_constant]] ConstantBuffer<DebugPush> debugPush;

// Whether the node's box meets the view: the box is not wholly outside any of the six planes.
bool inside(GroundView v, GroundNode n)
{
    const float3 centre = float3(n.rect.x + n.rect.z * 0.5, (n.heights.x + n.heights.y) * 0.5, n.rect.y + n.rect.z * 0.5);
    const float3 reach = float3(n.rect.z * 0.5, (n.heights.y - n.heights.x) * 0.5, n.rect.z * 0.5);
    for (uint k = 0; k < 6; ++k)
    {
        const float4 p = v.planes[k];
        if (dot(p.xyz, centre) + p.w + dot(abs(p.xyz), reach) < 0.0)
            return false;
    }
    return true;
}

// Whether the node's box comes nearer the viewer than `range`.
bool nearer(GroundView v, GroundNode n, float range)
{
    const float3 lo = float3(n.rect.x, n.heights.x, n.rect.y);
    const float3 hi = float3(n.rect.x + n.rect.z, n.heights.y, n.rect.y + n.rect.z);
    const float3 e = max(max(lo - v.camera.xyz, 0.0), v.camera.xyz - hi);
    return dot(e, e) < range * range;
}

// Whether the node, once reached, splits: it has children, and it has no ground of its own or its
// box comes nearer than the next level's range.
bool splits(GroundView v, GroundNode n)
{
    return (n.links.w & kGroundNodeSplits) != 0 &&
           (n.links.z == kGroundNoRegion || nearer(v, n, v.levels[n.links.y + 1].x));
}

// Whether a listed local light reaches the node's box (M6.7).
bool lit(GroundView v, LightReach lights, GroundNode n)
{
    const float3 centre = float3(n.rect.x + n.rect.z * 0.5, (n.heights.x + n.heights.y) * 0.5, n.rect.y + n.rect.z * 0.5);
    const float3 reach = float3(n.rect.z * 0.5, (n.heights.y - n.heights.x) * 0.5, n.rect.z * 0.5);
    return lightReaches(lights, v.camera.xyz, centre, reach);
}

void emit(uint list, uint capacity, GroundNode n, uint node, uint word, bool unlit)
{
    const uint kind = groundKind((word & kGroundItemQuarter) != 0, (n.links.w & kGroundNodeMainSplit) != 0) +
                      (unlit ? kGroundKinds : 0u);
    uint slot;
    g_rw[list].InterlockedAdd(kGroundListArgs + kind * kGroundArgsBytes + 4, 1, slot);
    if (slot >= capacity)
    {
        uint ignored;
        g_rw[list].InterlockedAdd(kGroundListDropped, 1, ignored);
        return;
    }
    g_rw[list].Store2(kGroundListItems + (kind * capacity + slot) * kGroundItemBytes, uint2(node, word));
}

// One thread per node. A node is drawn when it is inside the view, every ancestor splits and it does
// not; a child that stays outside its own level's range is drawn by its parent as a quarter, at the
// parent's level. A node without a region of its own is never drawn.
[shader("compute")]
[numthreads(64, 1, 1)]
void csSelect(uint3 id : SV_DispatchThreadID)
{
    const SelectPush p = selectPush;
    const GroundView v = g_buffers[p.viewBuffer].Load<GroundView>(p.viewOffset);
    if (id.x >= v.counts.x)
        return;
    const GroundNode n = loadGroundNode(p.nodes, id.x);
    if (!inside(v, n))
        return;
    uint ignored;
    g_rw[p.list].InterlockedAdd(kGroundListVisible, 1, ignored);

    // Every ancestor must split; a box inside its parent's is inside the view when the parent's is.
    for (uint a = n.links.x; a != kGroundNoNode;)
    {
        const GroundNode ancestor = loadGroundNode(p.nodes, a);
        if (!splits(v, ancestor))
            return;
        a = ancestor.links.x;
    }
    if (n.links.z == kGroundNoRegion)
        return;
    const uint level = n.links.y;
    if (n.links.x != kGroundNoNode && !nearer(v, n, v.levels[level].x))
        emit(p.list, v.counts.y, n, id.x, (level - 1) | kGroundItemQuarter, !lit(v, p.lights, n));
    else if (!splits(v, n))
        emit(p.list, v.counts.y, n, id.x, level, !lit(v, p.lights, n));
}

struct DebugOut
{
    float4 position : SV_Position;
    float3 colour : COLOR0;
};

// A colour per level, coarse to fine.
float3 levelColour(uint level)
{
    const float3 colours[8] = { float3(1.0, 0.2, 0.2), float3(1.0, 0.6, 0.1), float3(1.0, 1.0, 0.2),
                                float3(0.3, 1.0, 0.3), float3(0.2, 0.9, 1.0), float3(0.3, 0.4, 1.0),
                                float3(0.8, 0.3, 1.0), float3(1.0, 1.0, 1.0) };
    return colours[level % 8];
}

// Each item's outline on the ground: four sides of kSegments lines each, two vertices a line, at the
// ground's height of the node's region lifted by `lift`. Vertices past the list's count are clipped.
static const uint kSegments = 8;

[shader("vertex")]
DebugOut debugVs(uint id : SV_VertexID)
{
    const DebugPush p = debugPush;
    const bool quarter = (p.kind % kGroundKinds) >= 2;
    const uint perItem = 4 * kSegments * 2;
    const uint item = id / perItem;
    DebugOut o;
    o.colour = float3(0.0);
    if (item >= groundListCount(p.list, p.kind, p.capacity))
    {
        o.position = float4(0.0, 0.0, -1.0, 1.0);
        return o;
    }
    const uint2 entry = loadGroundItem(p.list, p.kind * p.capacity + item);
    const GroundNode n = loadGroundNode(p.nodes, entry.x);
    const uint corner = id % perItem;
    const uint side = corner / (kSegments * 2);
    const float t = float((corner % (kSegments * 2)) / 2 + (corner & 1)) / float(kSegments);
    // Inset a little, so neighbouring outlines stay apart.
    const float inset = n.rect.z * 0.01;
    const float2 a = n.rect.xy + inset, b = n.rect.xy + n.rect.z - inset;
    float2 xz;
    if (side == 0)
        xz = float2(lerp(a.x, b.x, t), a.y);
    else if (side == 1)
        xz = float2(b.x, lerp(a.y, b.y, t));
    else if (side == 2)
        xz = float2(lerp(b.x, a.x, t), b.y);
    else
        xz = float2(a.x, lerp(b.y, a.y, t));
    const FrameConstants f = loadFrame(p.frameBuffer, p.frameOffset);
    const HeightRegion r = loadHeightRegion(p.table, n.links.z);
    o.position = worldToClip(f, float3(xz.x, regionHeight(r, xz) + p.lift, xz.y));
    // Scene values are pre-exposed and tonemapped; kept low, so the tonemap leaves the hue.
    o.colour = levelColour(entry.y & 0xFF) * (quarter ? 0.15 : 0.35);
    return o;
}

[shader("fragment")]
float4 debugPs(DebugOut i) : SV_Target0
{
    return float4(i.colour, 1.0);
}
