// RoadCompiledRenderer's bodies that both renderer flavours build: the class, its reference
// counting, interface query and the queue insert, its two tables and their thunks, the seams the rest
// of the image reads it through, and its factory. Included inside namespace dice::hfe::geom by
// Geom/RoadCompiledRenderer.cpp (the D3D9 flavour, which adds the effect and the draw) and by
// RendVk/Adapter/RoadRenderers.cpp (the Vulkan flavour, rend-rewrite M5.13, which draws nothing:
// the roads are the ground overlay's). Moved unchanged from RoadCompiledRenderer.cpp; not a
// translation unit of its own. The includer declares g_RoadCompiledRenderer and defines the
// constructor, the destructor and onRenderPathNotification.
// From ModuleGeom's own getClassList and singleton table, both read:
//   sub_100518A0(821912, "dice.hfe.geom.RoadCompiledRenderer", RefFactory_geom_RoadCompiledRenderer)
//   { "RoadCompiledRenderer", &g_RoadCompiledRenderer, iid 820013, cid 821912, flags 2 }
extern const unsigned int CID_RoadCompiledRenderer = 821912u;
extern const unsigned int IID_IRoadCompiledRenderer = 820013u;

namespace {

unsigned int floatBits(float value)
{
    unsigned int bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

} // anonymous namespace

// Queues and draws compiled roads through MeshRendererCommon and RenderPathListener.
// The caller must set enabled/render-path state and bind the effect before rendering.
// The integer at +0x84 has an [UNRESOLVED] role. The camera constant stays zero;
// its intended writer remains [UNRESOLVED].
class RoadCompiledRenderer
{
public:
    RoadCompiledRenderer();
    ~RoadCompiledRenderer();


    int   addRef()        { return ++m_refCount; }             // +0x00 (answers the count)
    int   getRef() const  { return m_refCount; }               // +0x04
    int   release();                                           // +0x08
    void* queryInterface(unsigned int iid) const;              // +0x0C
    void  setSlot84(int value) { m_int84 = value; }            // +0x10
    int   getSlot84() const    { return m_int84; }             // +0x14
    void  setEnabled(unsigned char value) { m_enabled = value; }       // +0x18
    unsigned char getEnabled() const { return m_enabled; }             // +0x1C
    std::string& setName(const std::string& value) { return m_name = value; }   // +0x20
    std::string* getName() { return &m_name; }                        // +0x24

    // the work
    void add(RoadCompiled* road);
    void onRenderPathNotification();                           // (listener +0x0C)
    void drawAll();
    void updateFrameConstants();

    unsigned char getHemiDirectFlag() const { return m_hemiDirectFlag; }
    void setHemiDirectFlag(unsigned char value) { m_hemiDirectFlag = value; }

private:
    void bindEffect();

public:
    void* const*               m_vptr;                         // +0x00
    unsigned char              m_enabled;                      // +0x04
    unsigned char              m_pad05[3];
    std::string               m_name;                         // +0x08
    void* const*               m_listenerVptr;                 // +0x24
    int                        m_renderPath;                   // +0x28
    int                        m_refCount;                     // +0x2C
    dx9rend::Effect*           m_effect;                       // +0x30
    dx9rend::ShaderParameter*  m_paramWorldViewProjection;     // +0x34  "WorldViewProjection"
    dx9rend::ShaderParameter*  m_paramLocalEye;                // +0x38  "LocalEye"
    dx9rend::ShaderParameter*  m_paramTexBlendFactor;          // +0x3C  "TexBlendFactor"
    dx9rend::ShaderParameter*  m_paramFadeOut;                 // +0x40  "FadeOut"
    dx9rend::ShaderParameter*  m_paramTexLayer3;               // +0x44  "TEXLAYER3"
    dx9rend::ShaderParameter*  m_paramTexLayer4;               // +0x48  "TEXLAYER4"
    dx9rend::ShaderParameter*  m_paramTexLayer2;               // +0x4C  "TEXLAYER2"
    dx9rend::ShaderParameter*  m_paramWorldSpaceCamPos;        // +0x50  "WorldSpaceCamPos"
    dx9rend::ShaderParameter*  m_paramScaleY;                  // +0x54  "SCALEY"
    dx9rend::ShaderParameter*  m_paramSunColor;                // +0x58  "SUNCOLOR"
    dx9rend::ShaderParameter*  m_paramGIColor;                 // +0x5C  "GICOLOR"
    dx9rend::ShaderParameter*  m_paramFogRange;                // +0x60  "fogRange"
    dx9rend::ShaderParameter*  m_paramFogColor;                // +0x64  "fogColor"
    dx9rend::ShaderParameter*  m_paramTexProjOffset;           // +0x68  "TEXPROJOFFSET"
    dx9rend::ShaderParameter*  m_paramTexProjScale;            // +0x6C  "TEXPROJSCALE"
    dx9rend::ShaderParameter*  m_paramSinglePointColor;        // +0x70  "SINGLEPOINTCOLOR"
    dx9rend::ShaderParameter*  m_paramAmbientIlluminationRange;// +0x74  "AmbientIlluminationRange"
    RoadList                   m_roads;                        // +0x78
    int                        m_int84;                        // +0x84
    unsigned char              m_hemiDirectFlag;               // +0x88
    unsigned char              m_pad89[3];
    float                      m_viewDistanceScale;            // +0x8C
    float                      m_depthBias;                    // +0x90
    float                      m_slopeScaleDepthBias;          // +0x94
    IBase*                     m_heightmapCluster;             // +0x98
    Terrain*                   m_terrain;                      // +0x9C
    float                      m_worldSpaceCamPos[4];          // +0xA0
    float                      m_fadeOut[2];                   // +0xB0

private:
    RoadCompiledRenderer(const RoadCompiledRenderer&);
    RoadCompiledRenderer& operator=(const RoadCompiledRenderer&);
};

#if defined(_M_IX86)
static_assert(offsetof(RoadCompiledRenderer, m_enabled) == 0x04, "enabled byte at +0x04");
static_assert(offsetof(RoadCompiledRenderer, m_name) == 0x08, "name at +0x08");
#endif

namespace {

// The owner of the listener subobject (retail: listener - 0x24).
RoadCompiledRenderer* fromListener(void* listener)
{
    return reinterpret_cast<RoadCompiledRenderer*>(static_cast<unsigned char*>(listener)
                                                   - offsetof(RoadCompiledRenderer, m_listenerVptr));
}


// Primary-table thunks use __fastcall with unused EDX to match the __thiscall slots.

int RD9_THUNK rcr_addRef(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiledRenderer*>(self)->addRef();
}

int RD9_THUNK rcr_getRef(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiledRenderer*>(self)->getRef();
}

int RD9_THUNK rcr_release(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiledRenderer*>(self)->release();
}

void* RD9_THUNK rcr_queryInterface(void* self RD9_THUNK_EDX, unsigned int iid)
{
    return static_cast<RoadCompiledRenderer*>(self)->queryInterface(iid);
}

// +0x10 / +0x14 - the int at +0x84. [UNRESOLVED] role: StaticMeshRenderer's +0x10 is an empty body and
// its +0x14 answers 0; nothing recovered calls either on this singleton.
void RD9_THUNK rcr_setSlot84(void* self RD9_THUNK_EDX, int value)
{
    static_cast<RoadCompiledRenderer*>(self)->setSlot84(value);
}

int RD9_THUNK rcr_getSlot84(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiledRenderer*>(self)->getSlot84();
}

// +0x18, the one VideoOptions::apply calls. A single byte store.
void RD9_THUNK rcr_setEnabled(void* self RD9_THUNK_EDX, int value)
{
    static_cast<RoadCompiledRenderer*>(self)->setEnabled(static_cast<unsigned char>(value));
}

unsigned char RD9_THUNK rcr_getEnabled(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiledRenderer*>(self)->getEnabled();
}

// +0x20, 0x10121A10 - `add ecx, 8; jmp std::string::operator=(const std::string&)`: the import's
// mangled name pins the argument, and the assignment's result (the name) is what it answers.
std::string* RD9_THUNK rcr_setName(void* self RD9_THUNK_EDX, const std::string& value)
{
    return &static_cast<RoadCompiledRenderer*>(self)->setName(value);
}

std::string* RD9_THUNK rcr_getName(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiledRenderer*>(self)->getName();
}

void* const kPrimaryVtable[10] =
{
    reinterpret_cast<void*>(&rcr_addRef),          // +0x00
    reinterpret_cast<void*>(&rcr_getRef),          // +0x04
    reinterpret_cast<void*>(&rcr_release),         // +0x08
    reinterpret_cast<void*>(&rcr_queryInterface),  // +0x0C  (shared with MeshRendererCommon)
    reinterpret_cast<void*>(&rcr_setSlot84),       // +0x10
    reinterpret_cast<void*>(&rcr_getSlot84),       // +0x14
    reinterpret_cast<void*>(&rcr_setEnabled),      // +0x18
    reinterpret_cast<void*>(&rcr_getEnabled),      // +0x1C
    reinterpret_cast<void*>(&rcr_setName),         // +0x20
    reinterpret_cast<void*>(&rcr_getName)          // +0x24
};


// THE RenderPathListener table, 0x1021DABC - `this` is the +0x24 subobject. RendDX9Init.cpp dispatches
// the typed dx9rend::RenderPathListener slots onto these entries; renderFrame calls +0x0C directly.


// +0x00, 0x101C43C0 - `mov [ecx+4], arg`: the activated path into +0x28.
void RD9_THUNK rcr_onRenderPathActivated(void* self RD9_THUNK_EDX, int path)
{
    fromListener(self)->m_renderPath = path;
}

void RD9_THUNK rcr_onRenderPathDeactivated(void* RD9_THUNK_EDX) { }            // +0x04  0x10037D40 `ret`
void RD9_THUNK rcr_onRenderPathChanged(void* RD9_THUNK_EDX, int) { }           // +0x08  0x100E13B0 `retn 4`

// +0x0C, (`retn 4`) - the per-frame call. The argument (renderFrame passes 0) is not read.
void RD9_THUNK rcr_onRenderPathNotification(void* self RD9_THUNK_EDX, int)
{
    fromListener(self)->onRenderPathNotification();
}

// +0x10, 0x101A9A10 - `mov eax, [ecx+4]`.
int RD9_THUNK rcr_getCurrentRenderPath(void* self RD9_THUNK_EDX)
{
    return fromListener(self)->m_renderPath;
}

// PE 0x10145650. +0x14, (`retn 4`) - the name, constructed into the caller's hidden return slot.
std::string* RD9_THUNK rcr_getRenderPathListenerName(void* RD9_THUNK_EDX, std::string* out)
{
    new (out) std::string("RoadCompiledRenderer");
    return out;
}

#if !defined(_MSC_VER)
// [CHOSEN, not recovered] Match the shared consumer interface under the native ABI.
void* const kListenerVtable[] =
{
    BF2_NATIVE_SLOT(::dice::hfe::dx9rend::RenderPathListener, onRenderPathActivated, rcr_onRenderPathActivated),
    BF2_NATIVE_SLOT(::dice::hfe::dx9rend::RenderPathListener, onRenderPathDeactivated, rcr_onRenderPathDeactivated),
    BF2_NATIVE_SLOT(::dice::hfe::dx9rend::RenderPathListener, onRenderPathChanged, rcr_onRenderPathChanged),
    BF2_NATIVE_SLOT(::dice::hfe::dx9rend::RenderPathListener, onRenderPathNotification, rcr_onRenderPathNotification),
    BF2_NATIVE_SLOT(::dice::hfe::dx9rend::RenderPathListener, getCurrentRenderPath, rcr_getCurrentRenderPath),
    BF2_NATIVE_SLOT(::dice::hfe::dx9rend::RenderPathListener, getRenderPathListenerName, rcr_getRenderPathListenerName),
};
#else
void* const kListenerVtable[6] =
{
    reinterpret_cast<void*>(&rcr_onRenderPathActivated),       // +0x00
    reinterpret_cast<void*>(&rcr_onRenderPathDeactivated),     // +0x04
    reinterpret_cast<void*>(&rcr_onRenderPathChanged),         // +0x08
    reinterpret_cast<void*>(&rcr_onRenderPathNotification),    // +0x0C
    reinterpret_cast<void*>(&rcr_getCurrentRenderPath),        // +0x10
    reinterpret_cast<void*>(&rcr_getRenderPathListenerName)    // +0x14
};
#endif

} // anonymous namespace


// PE 0x10145690. At zero the destructor body runs and the block goes back to the engine heap.
int RoadCompiledRenderer::release()
{
    const int remaining = --m_refCount;
    if (!remaining)
    {
        this->~RoadCompiledRenderer();
        ::renddx9abi::engineFree(this);
    }
    return remaining;
}

// 0x10145610, a comdat-folded body shared with MeshRendererCommon: iid 1 and iid 820013 answer `this`.
void* RoadCompiledRenderer::queryInterface(unsigned int iid) const
{
    if (iid == RD9_IID_IBASE || iid == IID_IRoadCompiledRenderer)
        return const_cast<RoadCompiledRenderer*>(this);
    return 0;
}


// the sorted insert RoadCompiled::addToRenderQueue calls. The road goes in front of the
// first queued road whose template priority (+0x6C) is greater, or - under the same template - whose
// order (+0x190) is greater; otherwise at the end. Both compares are signed (`jl`). A different
// template of equal priority does not stop the walk, so equal-priority templates interleave in
// arrival order.

// PE 0x10145210
void RoadCompiledRenderer::add(RoadCompiled* road)
{
    RoadCompiledTemplate* const tmpl = road->m_template;
    RoadList::iterator where = m_roads.begin();
    if (where != m_roads.end())
    {
        const int priority = tmpl->m_priority;
        do
        {
            RoadCompiled* const queued = *where;
            RoadCompiledTemplate* const queuedTemplate = queued->m_template;
            if (priority < queuedTemplate->m_priority)
                break;
            if (tmpl == queuedTemplate && road->m_order < queued->m_order)
                break;
            ++where;
        }
        while (where != m_roads.end());
    }
    m_roads.insert(where, road);                           // 0x1013B1C0 + _Incsize + the link
}


// The seams the rest of the image uses.


// RoadCompiled::addToRenderQueue's insert (0x1015AE0B): the singleton is not tested.
void roadCompiledRendererAdd(RoadCompiled* road)
{
    static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))->add(road);
}

// RoadCompiled::updateChunkVisibility's `mov edx, g_RoadCompiledRenderer; fmul [edx+8Ch]` (0x1015AEA3).
float roadCompiledRendererViewDistanceScale()
{
    return static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))
        ->m_viewDistanceScale;
}

// PE 0x100285AF, inlined by Renderer +0x80. Caller guards the singleton.
// [CHOSEN, not recovered] Typed source bridge to the native field.
void roadCompiledRendererSetViewDistanceScale(float value)
{
    static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))
        ->m_viewDistanceScale = value;
}

// PE 0x100285EF, inlined by Renderer +0x88. Caller guards the singleton.
// [CHOSEN, not recovered] Typed source bridge to the native field.
void roadCompiledRendererSetDepthBias(float value)
{
    static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))
        ->m_depthBias = value;
}

// [CHOSEN, not recovered] Native owner bridges for the console's direct field accesses.
// PE 0x100B1FDB
unsigned char& roadCompiledRendererConsoleDisableFade(void* receiver)
{
    return static_cast<RoadCompiledRenderer*>(receiver)->m_hemiDirectFlag;
}

// PE 0x100B20E3
float& roadCompiledRendererConsoleDepthBias(void* receiver)
{
    return static_cast<RoadCompiledRenderer*>(receiver)->m_depthBias;
}

// PE 0x100B21E9
float& roadCompiledRendererConsoleSlopeScaleDepthBias(void* receiver)
{
    return static_cast<RoadCompiledRenderer*>(receiver)->m_slopeScaleDepthBias;
}

// PE 0x100B22EF
float& roadCompiledRendererConsoleLodDistanceModifier(void* receiver)
{
    return static_cast<RoadCompiledRenderer*>(receiver)->m_viewDistanceScale;
}

// renderFrame's `g_RoadCompiledRenderer + 36`: the listener subobject whose +0x0C it calls with 0.
void* roadCompiledRendererListener()
{
    return &static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))
        ->m_listenerVptr;
}

// Renderer::roadQueuePass (BF2Render.cpp, 0x1002A560) - the three things it reads off the singleton:
// the fade pair (+0xB0/+0xB4, sub_10038810) and the two bias words (+0x90/+0x94) it hands the
// StateManager as their bit patterns. Unguarded; roadQueuePass tests the singleton first.
const float* roadCompiledRendererFadeOut()
{
    return static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))->m_fadeOut;
}

unsigned int roadCompiledRendererDepthBiasBits()
{
    return floatBits(static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))
                         ->m_depthBias);
}

unsigned int roadCompiledRendererSlopeScaleDepthBiasBits()
{
    return floatBits(static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))
                         ->m_slopeScaleDepthBias);
}

void roadCompiledRendererSetHemiEnabled(unsigned char enabled)
{
    // Intentionally unguarded, matching HemiMapManager's +0x18 singleton dispatch.
    static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))->setEnabled(enabled);
}

unsigned char roadCompiledRendererGetHemiDirectFlag()
{
    // Capture is the one retail arm which guards the road singleton; absence records inverse=1.
    if (!g_RoadCompiledRenderer)
        return 0;
    return static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))
        ->getHemiDirectFlag();
}

void roadCompiledRendererSetHemiDirectFlag(unsigned char value)
{
    // The direct +0x88 byte store is guarded in retail, unlike the +0x18 virtual call above.
    if (g_RoadCompiledRenderer)
        static_cast<RoadCompiledRenderer*>(static_cast<void*>(g_RoadCompiledRenderer))
            ->setHemiDirectFlag(value);
}

// RefFactory_geom_RoadCompiledRenderer, 0x100B0A9C: `if (outer) return 0`, allocate the object
// (retail 0xB8 bytes), construct,
// then queryInterface through the new object without testing the allocation (a failed allocation
// faults at the QI, as shipped), and release it when the interface is refused.
IBase* __fastcall createRoadCompiledRenderer(unsigned int iid, IBase* outer)
{
    if (outer)
        return 0;

    void* const storage = ::renddx9abi::engineAlloc(sizeof(RoadCompiledRenderer));
    RoadCompiledRenderer* self = 0;
    if (storage)
        self = new (storage) RoadCompiledRenderer();

    void* const itf = self->queryInterface(iid);                                             // [eax+0Ch]
    if (!itf)
        self->release();                                                                     // [eax+8]
    return static_cast<IBase*>(itf);
}

