// The parameter handles: the process-wide owner every handle holds before an effect binds a
// compiled parameter to it, and ShaderParameter's forwards. Moved unchanged out of Effect.cpp
// (rend-rewrite M6.17) so the Vulkan build's effects (Code/RendVk/Adapter/Effects.cpp), which never
// bind one, hand out the same handles. Included inside namespace dice::hfe::dx9rend by both.

namespace {

// the process-wide owner used before an Effect has a compiled D3DX parameter.
// The five no-op setter bodies are the shared `retn 4` / `retn 8` functions at 0x100E13B0 and
// The two queries are exact false/zero bodies at 0x10083AF0 and 0x100ED3B0.
class DefaultParameterOwner final : public ParameterOwner
{
public:
    DefaultParameterOwner() : m_refCount(1) {}

    int getRef() const { return m_refCount; }
    int addRef() { return ++m_refCount; }
    int release()
    {
        const int remaining = --m_refCount;
        if (!remaining)
            ::renddx9abi::engineFree(this);
        return remaining;
    }
    void* getD3DXParam() const { return 0; }
    void setD3DXParam(void*) {}
    bool isParameterUsed() const { return false; }
    void setValue(const void*, unsigned int) {}
    void setBool(unsigned char) {}
    void setInt(int) {}
    void setFloat(float) {}
    void setMatrixPointerArray(const void* const*, unsigned int) {}
    unsigned int getTypeCode() const { return 0; }

private:
    int m_refCount; // +0x04
};

#if defined(_M_IX86)
static_assert(sizeof(DefaultParameterOwner) == 0x08,
              "dword_1023C3B8 owns the shipped eight-byte default parameter owner");
#endif

ParameterOwner* g_parameterOwner = 0; // dword_1023C3B8

} // anonymous namespace

// PE 0x100219E0 (listing read). The constructor deliberately has no owner-null guard;
// the destructor does.  Every remaining method is one typed virtual forward, matching the ten-byte
// 0x10021910..0x10021990 tail-dispatch family without source-level vtable indexing.
ShaderParameter::ShaderParameter(ParameterOwner* owner)
    : m_refCount(1)
    , m_owner(owner)
{
    m_owner->addRef();
}

// PE 0x100218C0.
ShaderParameter::~ShaderParameter()
{
    if (m_owner)
        m_owner->release();
    m_owner = 0;
}

int ShaderParameter::getRef() const { return m_refCount; }
int ShaderParameter::addRef() { return ++m_refCount; }

// PE 0x100222B0.
int ShaderParameter::release()
{
    const int remaining = --m_refCount;
    if (!remaining)
    {
        this->~ShaderParameter();
        ::renddx9abi::engineFree(this);
    }
    return remaining;
}

void* ShaderParameter::getD3DXParam() const { return m_owner->getD3DXParam(); }
// PE 0x10021920.
void ShaderParameter::setD3DXParam(void* handle) { m_owner->setD3DXParam(handle); }
bool ShaderParameter::isParameterUsed() const { return m_owner->isParameterUsed(); }
// PE 0x10021940.
void ShaderParameter::setValue(const void* data, unsigned int count)
{
    m_owner->setValue(data, count);
}
// PE 0x10021950.
void ShaderParameter::setBool(unsigned char value) { m_owner->setBool(value); }
// PE 0x10021960.
void ShaderParameter::setInt(int value) { m_owner->setInt(value); }
// PE 0x10021970.
void ShaderParameter::setFloat(float value) { m_owner->setFloat(value); }
// PE 0x10021980.
void ShaderParameter::setMatrixPointerArray(const void* const* matrices, unsigned int count)
{
    m_owner->setMatrixPointerArray(matrices, count);
}
unsigned int ShaderParameter::getTypeCode() const { return m_owner->getTypeCode(); }

void ShaderParameter::setOwner(ParameterOwner* owner)
{
    if (m_owner)
        m_owner->release();
    m_owner = owner;
    m_owner->addRef();
}
