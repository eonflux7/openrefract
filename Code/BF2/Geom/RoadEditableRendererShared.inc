// RoadEditableRenderer's bodies that both renderer flavours build: construction, reference counting,
// interface query, the queue's add and remove, the flag and the factory. Included inside namespace
// dice::hfe::geom by Geom/RoadEditableRenderer.cpp (the D3D9 flavour, which adds drawAll) and by
// RendVk/Adapter/RoadRenderers.cpp (the Vulkan flavour, rend-rewrite M5.13). Moved unchanged from
// RoadEditableRenderer.cpp; not a translation unit of its own.
// dword_1021AEC8 - 821913, read as data by getClassList (0x100C8315).
extern const unsigned int CID_RoadEditableRenderer = 821913u;

namespace {

// dword_1021AE4C - 820020, the one id queryInterface tests after IBase's 1; read as data.
const unsigned int kIID_IRoadEditableRenderer = 820020u;

} // anonymous namespace

// vptr, refCount 1, the flag byte 0, the empty list, +0x18 = 0.
// PE 0x10144440
RoadEditableRenderer::RoadEditableRenderer()
    : m_refCount(1)
    , m_flag08(0)
    , m_mode(0)
{
}

void RoadEditableRenderer::addRef()
{
    ++m_refCount;                                                            // (shared)
}

int RoadEditableRenderer::getRef()
{
    return m_refCount;                                                       // (shared)
}

// 0x10144760: `--ref`; at zero the vptr is restored, the list destroyed (0x1000EAD0) and the block
// returned to the engine heap.
int RoadEditableRenderer::release()
{
    const int count = --m_refCount;
    if (!count)
    {
        this->~RoadEditableRenderer();
        ::renddx9abi::engineFree(this);
    }
    return count;
}

// 0x10144670: 1 answers `this`; otherwise the branch-free "820020 ? this : 0".
void* RoadEditableRenderer::queryInterface(unsigned int iid) const
{
    RoadEditableRenderer* const self = const_cast<RoadEditableRenderer*>(this);
    if (iid == RD9_IID_IBASE)
        return static_cast<IRoadEditableRenderer*>(self);
    return iid == kIID_IRoadEditableRenderer ? static_cast<IRoadEditableRenderer*>(self) : 0;
}

// find(begin, end, road); only when absent, push_back (_Buynode(head, head->prev) and
// the _Incsize test).
void RoadEditableRenderer::add(IRoadEditable* road)
{
    for (RoadEditableList::iterator node = m_roads.begin(); node != m_roads.end(); ++node)
    {
        if (*node == road)
            return;
    }
    m_roads.push_back(road);
}

// erase(find(begin, end, road)): the first match only; the shipped erase's own `node != head`
// guard makes an absent road a no-op.
// PE 0x101443F0
void RoadEditableRenderer::remove(IRoadEditable* road)
{
    RoadEditableList::iterator node = m_roads.begin();
    while (node != m_roads.end() && *node != road)
        ++node;
    if (node != m_roads.end())
        m_roads.erase(node);
}

void RoadEditableRenderer::setFlag08(bool value)    { m_flag08 = value ? 1 : 0; }
bool RoadEditableRenderer::getFlag08()              { return m_flag08 != 0; }


// RefFactory refuse aggregation, the object (retail 0x1C bytes), construct, QI with NO null
// test on the object (shipped), release on refusal.

IBase* __fastcall createRoadEditableRenderer(unsigned int iid, IBase* outer)
{
    if (outer)
        return 0;

    void* const storage = ::renddx9abi::engineAlloc(sizeof(RoadEditableRenderer));
    RoadEditableRenderer* self = 0;
    if (storage)
        self = new (storage) RoadEditableRenderer();

    IBase* const result = static_cast<IBase*>(self->queryInterface(iid));    // [eax+0Ch]
    if (!result)
        self->release();                                                     // [eax+8]
    return result;
}

