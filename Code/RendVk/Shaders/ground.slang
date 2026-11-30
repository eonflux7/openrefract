// rend-rewrite M4.4: the ground's node table and node lists (Ground/Blocks.h) for the passes that
// read them: the selection and its debug view (groundpasses.slang), and the terrain's draw (M4.5).
// No entry points of its own. Native (README, Rules).
module ground;

import bindless;

#include "Ground/Blocks.h"

public GroundNode loadGroundNode(uint nodes, uint node)
{
    return g_buffers[nodes].Load<GroundNode>(node * 48);
}

// The number of items of a node list: its full nodes, or with `quarter` its quarters, at most
// `capacity`.
public uint groundListCount(uint list, bool quarter, uint capacity)
{
    const uint at = quarter ? kGroundListQuarterArgs : kGroundListFullArgs;
    return min(g_buffers[list].Load(at + 4), capacity);
}

// Item `index` of a node list's full nodes, or with `quarter` of its quarters: x the node, y its
// level word (kGroundItemQuarter and the level whose grid it is drawn with).
public uint2 loadGroundItem(uint list, bool quarter, uint capacity, uint index)
{
    const uint first = kGroundListItems + (quarter ? capacity * kGroundItemBytes : 0);
    return g_buffers[list].Load2(first + index * kGroundItemBytes);
}
