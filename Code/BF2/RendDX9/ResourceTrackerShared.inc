// The resource tracker: the bytes the renderer's vertex and index buffers (and textures) hold, by
// kind, for the memory statistics. Moved unchanged out of BufferManager.cpp (rend-rewrite M6.17) so
// the Vulkan build's buffers (Code/RendVk/Adapter/Buffers.cpp) keep the same tracker. Included
// inside namespace dice::hfe::dx9rend by both.

namespace {

// [INFERRED] placement beside the buffer consumers; the original translation unit is unattested.
struct ResourceInfo
{
    unsigned int bytes;
    std::string name;
    int pool;
    void* owner;
};

typedef std::map<void*, ResourceInfo> ResourceMap;
// PE 0x101CC9C0 constructs four maps at 0x1023EA9C, twelve retail bytes apart.
ResourceMap resourceMaps[4];

// PE 0x10048AE0: map::operator[], with unsigned pointer ordering in the x86 image.
ResourceInfo& resourceInfo(ResourceMap& resources, void* resource)
{
    return resources[resource];
}

} // anonymous namespace

// PE 0x10047E70. Keep the repeated subscripts and preserve an existing name for an empty input.
void resourceTrackerRegister(unsigned int kind, void* resource, unsigned int bytes,
                             const std::string& name, const int* pool, void* owner)
{
    ResourceMap& resources = resourceMaps[kind];
    resourceInfo(resources, resource).bytes = bytes;
    if (!name.empty())
        resourceInfo(resources, resource).name = name;
    resourceInfo(resources, resource).pool = *pool;
    resourceInfo(resources, resource).owner = owner;
}

// PE 0x10047EE0, with equal_range at 0x100483F0 and range erase at 0x10048B80.
void resourceTrackerRemove(unsigned int kind, void* resource)
{
    ResourceMap& resources = resourceMaps[kind];
    const std::pair<ResourceMap::iterator, ResourceMap::iterator> range =
        resources.equal_range(resource);
    resources.erase(range.first, range.second);
}

// PE 0x10047D90.
unsigned int resourceTrackerBytes(unsigned int kind)
{
    unsigned int bytes = 0;
    const ResourceMap& resources = resourceMaps[kind];
    for (ResourceMap::const_iterator it = resources.begin(); it != resources.end(); ++it)
        bytes += it->second.bytes;
    return bytes;
}

// PE 0x10047DF0. Unreachable in 1.50: no code or data references except the four calls of the
// device-list destructor (PE 0x10002460). Walks the tracker map of the given kind in order and does
// nothing with the entries.
void resourceTrackerWalk(unsigned int kind)
{
    const ResourceMap& resources = resourceMaps[kind];
    for (ResourceMap::const_iterator it = resources.begin(); it != resources.end(); ++it)
    {
    }
}

// PE 0x10047E50.
unsigned int resourceTrackerTotalBytes()
{
    unsigned int bytes = 0;
    for (unsigned int kind = 0; kind != 4; ++kind)
        bytes += resourceTrackerBytes(kind);
    return bytes;
}
