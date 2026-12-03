// Path: attested by RendDX9.dll __FILE__ at 0x101E2740 (shader build, line 410).
// Ra shader lookup, construction, parameter registration and binding, recovered
// from RendDX9.dll 1.50 (PE only). Each shader owns a queue in the shared Ra table.
// Lookup preserves the default fallback and repeated find-or-create call.

#ifdef BF2_IMAGE_RENDDX9

#include "../../../RendDX9Abi/ThunkAbi.h"
#include "RaShader.h"
#include "../../Core/StringUtil.h"           // getLowerCase (sub_10074E80)
#include "../Texture.h"                    // EngineTexture - the engine-texture holder apply
#include "../../Geom/MeshTemplate.h"       // geom::RaMaterialParameters - the constructor's temporary

#include "../../../RendDX9Abi/BfMemory.h"
#include "../../../RendDX9Abi/D3dx9Sdk.h"
#include "../../../RendDX9Abi/Frontier.h"
#include "../../../RendDX9Abi/HfeAbi.h"
#include "../../../RendDX9Abi/PluginAbi.h"
#include "../../../RendDX9Abi/PluginEntry.h"

#include <new>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace dice {
namespace hfe {
namespace dx9rend {

extern void* g_raShaderConstants;    // RenderQueues.cpp - dword_1023DDBC, the process-wide block

// RendDX9Init.cpp - dword_1023B970, the base object.  Two bytes of it are read from this file:
// +0x0C (the D3D device the shader constructor copies) and +0x102 (the [UNRESOLVED] flag
// find-or-create's tail gates on, the same byte BF2Render.cpp's step 14 tests).
extern void* g_rendererBase;

namespace Ra {

#include "RaParameterBlocksShared.inc"   // the parameter blocks and descriptors (CPU data)

namespace {

struct RaVertexElementEntry { const char* name; const RaVertexElementDesc* desc; };

// Preserve registration order; five temporary blocks are constructed between entries 20 and 21.
const RaVertexElementEntry kRaVertexElements[26] =
{
    { "Position",             &g_desc_1023EF04 },   //  1
    { "PositionPacked",       &g_desc_1023ED9C },   //  2
    { "Normal",               &g_desc_1023EF7C },   //  3
    { "NormalPacked8",        &g_desc_1023EE14 },   //  4
    { "NormalPacked16",       &g_desc_1023EF54 },   //  5
    { "TBase2D",              &g_desc_1023ED4C },   //  6
    { "TBasePacked2D",        &g_desc_1023EDEC },   //  7
    { "TDetail2D",            &g_desc_1023F01C },   //  8
    { "TDetailPacked2D",      &g_desc_1023EE8C },   //  9
    { "TDirt2D",              &g_desc_1023EFCC },   // 10
    { "TDirtPacked2D",        &g_desc_1023EFA4 },   // 11
    { "TCrack2D",             &g_desc_1023F044 },   // 12
    { "TCrackPacked2D",       &g_desc_1023EE3C },   // 13
    { "TLightMap2D",          &g_desc_1023EF2C },   // 14
    { "TLightMapPacked2D",    &g_desc_1023EE64 },   // 15
    { "TangentSpace",         &g_desc_1023EFF4 },   // 16
    { "TangentSpacePacked8",  &g_desc_1023EEB4 },   // 17
    { "TangentSpacePacked16", &g_desc_1023EDC4 },   // 18  <- first row using the out-of-line push
    { "Bone4Idcs",            &g_desc_1023EEDC },   // 19
    { "Bone2Weights",         &g_desc_1023ED74 },   // 20  <- THE five stack blocks GO here
    { "TUVAnimation2D",       &g_desc_1023F01C },   // 21
    { "TUVAnimationPacked2D", &g_desc_1023EE8C },   // 22
    { "Position0",            &g_desc_1023EF04 },   // 23
    { "Position1",            &g_desc_1023EF04 },   // 24
    { "PositionPacked0",      &g_desc_1023ED9C },   // 25
    { "PositionPacked1",      &g_desc_1023ED9C }    // 26
};

const unsigned int kRaVertexElementSplit = 20;   // rows [0,20) run before the blocks, [20,26) after

// sub_10011220 (PE 0x10011220) - push_back on the name vector.  The `0x92492493` multiply in the
// shipped body is the compiler's division by 28, i.e. VC7.1's sizeof(std::string).
void raPushName(std::vector<std::string>& v, const std::string& name)
{
    v.push_back(name);
}

// sub_1004D3E0 (PE 0x1004D3E0) and its seventeen inlined copies - push_back of one dword.
void raPushDescriptor(std::vector<const RaVertexElementDesc*>& v, const RaVertexElementDesc* desc)
{
    v.push_back(desc);
}


// Preserve the seven-slot table and its trailing null entry.

extern void* const kRaShaderVtable[8];

// PE 0x1004DB40 (also 0x1004DB70). The destructor body is the separate 0x1004DB70 function, reached here through the implicit destructor.
void* RD9_THUNK ras_slot00(void* self RD9_THUNK_EDX, unsigned int flags)
{
    RaShader* const shader = static_cast<RaShader*>(self);
    shader->m_vptr = const_cast<void**>(kRaShaderVtable);
    // The implicit destructor unwinds the technique map, declaration vectors/name,
    // and the three arrays of parameter vectors in the shipped reverse member order.
    // The queue, device and compiled effect are borrowed here; retail does not release them.
    shader->~RaShader();
    if (flags & 1u)
        ::renddx9abi::engineFree(shader);
    return self;
}

// +0x08 .. +0x18 - ; thin __fastcall adapters over the typed members below, as
// slot +0x04's is.  +0x08 and +0x10 .. +0x18 take the entry on the stack (`retn 4`); +0x0C takes
// nothing.
unsigned int RD9_THUNK ras_slot08(void* self RD9_THUNK_EDX, RenderQueueEntry* entry)
{
    return static_cast<RaShader*>(self)->begin(entry);
}
void RD9_THUNK ras_slot0C(void* self RD9_THUNK_EDX)
{
    static_cast<RaShader*>(self)->end();
}
void RD9_THUNK ras_slot10(void* self RD9_THUNK_EDX, RenderQueueEntry* entry)
{
    static_cast<RaShader*>(self)->applyInstanceParameters(entry);
}
void RD9_THUNK ras_slot14(void* self RD9_THUNK_EDX, RenderQueueEntry* entry)
{
    static_cast<RaShader*>(self)->applyTemplateParameters(entry);
}
void RD9_THUNK ras_slot18(void* self RD9_THUNK_EDX, RenderQueueEntry* entry)
{
    static_cast<RaShader*>(self)->draw(entry);
}

// +0x04, sub_1004B4E0.  `__thiscall`, no stack arguments (the body's terminator is a bare `retn`),
// the result in al.  Written as the table's other entries are: a thin __fastcall adapter over the
// typed member, so nothing in the table is a raw seam with an invented signature.
unsigned char RD9_THUNK ras_slot04(void* self RD9_THUNK_EDX)
{
    return static_cast<RaShader*>(self)->build() ? 1u : 0u;
}

void* const kRaShaderVtable[8] =
{
    reinterpret_cast<void*>(&ras_slot00),
    reinterpret_cast<void*>(&ras_slot04),
    reinterpret_cast<void*>(&ras_slot08),
    reinterpret_cast<void*>(&ras_slot0C),
    reinterpret_cast<void*>(&ras_slot10),
    reinterpret_cast<void*>(&ras_slot14),
    reinterpret_cast<void*>(&ras_slot18),
    0                                        // +0x1C - null in the shipped table too
};

// Compatibility FileInfo storage must include its live string and all 64 bytes.
// Existence checks discard the fields, but the file manager still writes the whole record.

bool fileManagerResolves(const std::string& path)
{
    // [CHOSEN, not recovered] Permit loading before the host publishes FileManager.
    if (!::dice::hfe::fileManager)
        return false;

    const ::renddx9abi::HostString hostPath = ::renddx9abi::makeHostString(path);

    ::dice::hfe::io::FileInfo info;
    return ::dice::hfe::fileManager->getFileInfo(hostPath, info);
}

// sub_10075110, case-insensitive find, reproduced here rather than reached because
// Geom/StaticMeshTemplate.cpp's copy of it is file-local to that translation unit.  Both lower a
// copy of each string with pathToLower and run std::string::find on the lowered pair.
bool raContainsInsensitive(const std::string& haystack, const std::string& needle)
{
    std::string loweredHaystack(haystack.c_str());
    std::string loweredNeedle(needle.c_str());
    pathToLower(loweredHaystack);
    pathToLower(loweredNeedle);
    return ::strstr(loweredHaystack.c_str(), loweredNeedle.c_str()) != 0;
}


// Shared formatting buffer; overflow replaces the message with a fixed warning.
char g_raFormatBuffer[0x1000];

void raFormatString(std::string& out, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    const int written = ::_vsnprintf(g_raFormatBuffer, 0xFFF, format, args);
    va_end(args);

    if (written != -1)
        g_raFormatBuffer[written] = '\0';
    else
        ::sprintf(g_raFormatBuffer, "%s",
                  "WARNING: The original message was too long for formatString(). \n");

    out = g_raFormatBuffer;
}

// std::operator==<char>(const string&, const string&) - size first, then a byte compare, as the
// shipped inline expansion does.
bool raStringEqual(const std::string& a, const std::string& b)
{
    return a.size() == b.size() && ::memcmp(a.c_str(), b.c_str(), a.size()) == 0;
}

// sub_1004C990, std::find over a std::string array.  Returns the element index or
// -1.  The shipped body returns the iterator through a hidden ecx return slot and every caller then
// does the same `(found - _First) / 28` division; folding that in here changes nothing observable.
int raFindString(const std::vector<std::string>& names, const std::string& wanted)
{
    std::vector<std::string>::const_iterator it = names.begin();
    for (; it != names.end(); ++it)
        if (raStringEqual(*it, wanted))
            break;
    if (it == names.end())
        return -1;
    return static_cast<int>(it - names.begin());
}

// sub_1004CA60, the plain-name lookup, `retn 4`.
template <typename Names>
int raRegistryIndexOfPlain(const Names& names, const std::string& parameter)
{
    return raFindString(names, parameter);
}

// PE 0x1004CCE0 (listing read).
// Returns the name-registry index, trying the shader-model suffix before the plain name.
// The result is an index into the parallel offset table, not a byte offset.
template <typename Names>
int raRegistryIndexOf(const Names& names, const std::string& parameter, int shaderModel)
{
    int index = -1;
    {
        std::string versioned;
        raFormatString(versioned, "%s_%iX", parameter.c_str(), shaderModel);
        index = raFindString(names, versioned);
    }
    if (index < 0)
        return raRegistryIndexOfPlain(names, parameter);
    return index;
}

// One registry probe, written the way the shipped body writes it: build a temporary std::string,
// ask, destroy the temporary; and on a hit build a second temporary and ask again for the value.
// Two calls and two temporaries per hit - folded into one lookup it would still answer the same,
// but the doubling is what the instruction stream does.
template <typename Names>
void raProbeRegistry(const Names& names, unsigned int blockIndex,
                     const char* parameter, int shaderModel,
                     RaBoundParameter& record, unsigned int& block)
{
    {
        const std::string probe(parameter);
        if (raRegistryIndexOf(names, probe, shaderModel) == -1)
            return;
    }
    block = blockIndex;
    {
        const std::string fetch(parameter);
        record.offset = raRegistryIndexOf(names, fetch, shaderModel);
    }
    record.name = parameter;
}

// Monotonically assigned shader-build serial.
unsigned int g_raShaderBuildSerial = 0;

} // anonymous namespace


// sub_1004BDC0, the 0x178-byte shader's constructor.

RaShader::RaShader(const std::string& shaderName, void* renderQueue)
    : m_name(shaderName)     // +0x118 - a copy of the caller's lowered name.  The shipped body
                             // builds it between the seventeen vector clears and the +0x134 byte;
                             // a member initialiser is the only way to say that in source without
                             // constructing the string twice.
{
    m_queue = renderQueue;                       // +0x04, written before the vptr
    m_vptr  = const_cast<void*>(static_cast<const void*>(kRaShaderVtable));

    // The seventeen vectors at +0x08 .. +0x108 are constructed empty, which is what the shipped
    // constructor's _First/_Last/_End clears amount to.

    m_byte134  = 1;
    m_pad135[0] = m_pad135[1] = m_pad135[2] = 0;
    m_dword138 = 0;
    m_float150 = 1.0f;
    m_queueProfiler = 0;

    // The technique map at +0x158 is constructed empty too (sub_1004CAF0's 24-byte sentinel).

    m_activeTechnique = 0;
    m_technique = 0;
    m_effect    = 0;
    m_built     = 0;
    m_pad171[0] = m_pad171[1] = m_pad171[2] = 0;
    m_buildSerial = -1;

    // g_rendererBase[+0x0C] - the D3D device.  Read straight out of the base object, exactly as
    // Texture.cpp and QueryManager.cpp read it, rather than from any renderer accessor.  The
    // shipped pair is two instructions with no test (`mov edx, dword_1023B970; mov eax, [edx+0Ch]`);
    // the null test below is the same deviation every other recovered reader of that global in this
    // tree takes, including BF2Render.cpp's step 14 and Ra/EffectManager.cpp's define builder.
    m_device = 0;
    if (g_rendererBase)
    {
        m_device = static_cast<const RendDX9Base*>(g_rendererBase)->device;
    }

    // Rows 1..20 of the vertex-element table.
    for (unsigned int i = 0; i < kRaVertexElementSplit; ++i)
    {
        std::string name(kRaVertexElements[i].name);
        raPushName(m_vertexElementNames, name);
        raPushDescriptor(m_vertexElementDescriptors, kRaVertexElements[i].desc);
    }


    // Temporary parameter blocks trigger one-time registry initialization.
    // Preserve construction and destruction order, including light-array teardown first.
    // The material block is 0x150 bytes and the constants block 0xAFC on x86; both are native
    // sizes on x64 (issue #7).
    alignas(geom::RaMaterialParameters)
        unsigned char materialStorage[sizeof(geom::RaMaterialParameters)];
    alignas(void*) unsigned char constantsStorage[kRaShaderConstantsSize];
    alignas(RaLightingParameters) unsigned char lightingStorage[sizeof(RaLightingParameters)];
    alignas(RaObjectParameters) unsigned char   objectStorage[sizeof(RaObjectParameters)];
    RaLightArrayParameters lightArrayStorage;

    raMaterialParametersConstruct(materialStorage);
    raLightingParametersConstruct(lightingStorage);
    raObjectParametersConstruct(objectStorage);

    // sub_10038BF0(stack, 0xFFFFFFFF) - a whole RaShaderConstants built on this frame with the
    // device argument -1.  Not a typo in the transcription: `push 0FFFFFFFFh`.  All ones on x64.
    raShaderConstantsConstructInPlace(constantsStorage,
                                      reinterpret_cast<void*>(~static_cast<uintptr_t>(0)));

    raLightArrayParametersConstruct(&lightArrayStorage);

    // Rows 21..26 of the vertex-element table, with the blocks alive.
    for (unsigned int i = kRaVertexElementSplit; i < 26; ++i)
    {
        std::string name(kRaVertexElements[i].name);
        raPushName(m_vertexElementNames, name);
        raPushDescriptor(m_vertexElementDescriptors, kRaVertexElements[i].desc);
    }

    raLightArrayParametersDestroyInline(&lightArrayStorage);  // the one inlined store
    raShaderConstantsDestroyInPlace(constantsStorage);
    raObjectParametersDestroy(objectStorage);
    raLightingParametersDestroy(lightingStorage);
    raMaterialParametersDestroy(materialStorage);
}


// Render-queue shader application helpers.

namespace {

// dword_1023F3D4 - read by sub_1004B340 alone and written by nothing in the image: the entry's
// clip planes are never released after use in retail.  Kept as the word it is.
unsigned int g_raReleaseClipPlanesAfterUse = 0;

} // anonymous namespace

// Maps each valid effect technique's case-insensitive name hash to its handle.
// PE 0x1004B2A0.
void RaShader::fillTechniqueMap()
{
    D3DXHANDLE handle = 0;
    for (long hr = static_cast<ID3DXEffect*>(m_effect)->FindNextValidTechnique(0, &handle);
         hr >= 0;
         hr = static_cast<ID3DXEffect*>(m_effect)->FindNextValidTechnique(handle, &handle))
    {
        if (!handle)
            break;
        // Shipped defect: a failed descriptor query leaves the name unchecked.
        D3DXTECHNIQUE_DESC desc;
        static_cast<ID3DXEffect*>(m_effect)->GetTechniqueDesc(handle, &desc);
        const unsigned int key = raHashString(std::string(desc.Name));
        m_techniques[key] = ::renddx9abi::d3dxHandleValue(handle);   // sub_1004D9C0 / sub_1004D460
    }
}

// sub_1004B3D0, PE 0x1004B3D0.  An empty map is filled first.  A miss inserts a null entry for
// the key (operator[] semantics, as shipped) and answers false with nothing else changed.
bool RaShader::selectTechnique(unsigned int key)
{
    if (m_techniques.empty())
        fillTechniqueMap();
    void* const handle = m_techniques[key];
    if (!handle)
        return false;
    m_activeTechnique = handle;
    return true;
}

// +0x08, sub_1004B410 (0xC9 B).
unsigned int RaShader::begin(RenderQueueEntry* entry)
{
    if (!m_built && !slot04())                                    // the +0x04 build, by vtable
        return 0;

    unsigned int passes = 0;
    if (m_effect)
    {
        if (entry->techniqueKey)
        {
            if (!selectTechnique(entry->techniqueKey))
                m_activeTechnique = m_technique;
        }
        else
        {
            m_activeTechnique = m_technique;
        }
        stateManagerPush();
        shaderManagerSetActiveRaEffect(m_effect);
        static_cast<ID3DXEffect*>(m_effect)->SetTechnique(
            ::renddx9abi::d3dxHandle(m_activeTechnique));
        static_cast<ID3DXEffect*>(m_effect)->Begin(&passes, 7u);
        applyParameterSet(m_globalParameters, entry);            // sub_1004B210(this + 0x58)
    }

    return passes;
}

// +0x0C, sub_1004AEA0.
void RaShader::end()
{
    if (!m_effect)
        return;
    static_cast<ID3DXEffect*>(m_effect)->End();
    shaderManagerSetActiveRaEffect(0);
    stateManagerPop();
}


void RaShader::beginPass(unsigned int pass)
{
    if (m_effect)
        static_cast<ID3DXEffect*>(m_effect)->BeginPass(pass);
}

// PE 0x1004AF10.
void RaShader::endPass()
{
    if (m_effect)
        static_cast<ID3DXEffect*>(m_effect)->EndPass();
}

// +0x10, sub_1004B340 (0x8A B).  The instance set (effect-gated), then every 16-byte plane of the
// entry's lighting.tail0FC onto the device as a clip plane, indexed from 0.
void RaShader::applyInstanceParameters(RenderQueueEntry* entry)
{
    if (m_effect)
        applyParameterSet(m_instanceParameters, entry);           // sub_1004B210(this + 0x08)

    std::vector<unsigned char>& planes = entry->lighting.tail0FC;
    const unsigned int planeCount = static_cast<unsigned int>(planes.size()) / 16;
    for (unsigned int index = 0; index < planeCount; ++index)
        m_device->SetClipPlane(index, reinterpret_cast<const float*>(&planes[16 * index]));   // device +0xDC

    if (g_raReleaseClipPlanesAfterUse)                            // dword_1023F3D4, never set
        std::vector<unsigned char>().swap(planes);
}

// +0x14, sub_1004B280.
void RaShader::applyTemplateParameters(RenderQueueEntry* entry)
{
    if (m_effect)
        applyParameterSet(m_templateParameters, entry);           // sub_1004B210(this + 0xA8)
}

// sub_1004B210, PE 0x1004B210.  One five-vector set against the entry's blocks, in the shipped
// order: the material block, the object block, the process-wide RaShaderConstants, the light
// array, the lighting block.
void RaShader::applyParameterSet(std::vector<RaBoundParameter>* set, RenderQueueEntry* entry)
{
    applyParameterVector(entry->materialParameters, set[0]);
    applyParameterVector(entry->objectParameters,   set[1]);
    applyParameterVector(g_raShaderConstants,       set[2]);      // dword_1023DDBC
    applyParameterVector(&entry->lightArray,        set[4]);
    applyParameterVector(&entry->lighting,          set[3]);
}

// sub_1004D280, PE 0x1004D280.  For every 80-byte bound parameter: its registry index, through the
// block's own offset vector (the word after the block's vptr -> std::vector<int>), names the byte
// offset of the holder inside the block; the holder's slot 0 applies it to this shader's effect
// under the bound D3DXHANDLE.  No null test on the block, the registry or the holder, as shipped.
void RaShader::applyParameterVector(void* block, const std::vector<RaBoundParameter>& parameters)
{
    const unsigned int count = static_cast<unsigned int>(parameters.size());
    if (!count)
        return;

    typedef int (__thiscall* ApplyFn)(void*, void*, void*);
    struct BlockHeader { void* vptr; const std::vector<int>* registry; };
    unsigned char* const bytes = static_cast<unsigned char*>(block);
    const std::vector<int>& offsets = *reinterpret_cast<const BlockHeader*>(bytes)->registry;
    for (unsigned int i = 0; i < count; ++i)
    {
        const RaBoundParameter& bound = parameters[i];
        unsigned char* const holder = bytes + offsets[bound.offset];
        reinterpret_cast<ApplyFn>((*reinterpret_cast<void***>(holder))[0])(
            holder, m_effect, bound.handle);
    }
}

// +0x18, sub_1004AF30 (0x8C B).  The material's primitive count decides everything; the vertex
// count is fetched beside it and not used until the argument list.  Then the state manager's
// pre-draw apply and the device's DrawIndexedPrimitive straight from the material's getters, the
// entry's lighting.tail10C added to the index start - no renderer wrapper, no statistics.  The
// getters are the StaticMeshMaterial table's, by slot: +0x10 primitives, +0x08 vertices, +0x20
// index start, +0x1C the zero slot, +0x18 vertex start, +0x14 the primitive type word.
void RaShader::draw(RenderQueueEntry* entry)
{
    typedef int (__thiscall* IntSlotFn)(void*);
    void* const material = entry->material;
    void** const slots = *static_cast<void***>(material);

    const int primitiveCount = reinterpret_cast<IntSlotFn>(slots[0x10 / 4])(material);
    (void)reinterpret_cast<IntSlotFn>(slots[0x08 / 4])(material);
    if (!primitiveCount)
        return;

    stateManagerPreDrawApply();

    const int startIndex  = reinterpret_cast<IntSlotFn>(slots[0x20 / 4])(material)
                          + static_cast<int>(entry->lighting.tail10C);
    const int numVertices = reinterpret_cast<IntSlotFn>(slots[0x08 / 4])(material);
    const int minIndex    = reinterpret_cast<IntSlotFn>(slots[0x1C / 4])(material);
    const int baseVertex  = reinterpret_cast<IntSlotFn>(slots[0x18 / 4])(material);
    const int type        = reinterpret_cast<IntSlotFn>(slots[0x14 / 4])(material);
    m_device->DrawIndexedPrimitive(static_cast<D3DPRIMITIVETYPE>(type), baseVertex,
                                   static_cast<UINT>(minIndex), static_cast<UINT>(numVertices),
                                   static_cast<UINT>(startIndex),
                                   static_cast<UINT>(primitiveCount));   // device +0x148
}

// sub_1004AFD0, read in full. GetParameterByName(0, "ShaderVersion") is D3DX slot +0x24 and GetInt
// slot +0x6C.
int* RaShader::shaderVersion()
{
    if (!m_effect)
    {
        slot04();
        if (!m_effect)
        {
            m_byte134 = 1;
            m_dword138 = 0;
            return reinterpret_cast<int*>(&m_dword138);
        }
    }
    if (m_byte134)
    {
        const D3DXHANDLE handle =
            static_cast<ID3DXEffect*>(m_effect)->GetParameterByName(0, "ShaderVersion");
        int value = 0;
        int read = 0;
        if (handle)
        {
            if (static_cast<ID3DXEffect*>(m_effect)->GetInt(handle, &read) >= 0)
                value = read;
            else
                value = 0;
        }
        m_dword138 = static_cast<unsigned int>(value);
        m_byte134 = 0;
    }
    return reinterpret_cast<int*>(&m_dword138);
}

// off_101E2958 slot +0x04.  The shipped lookups reach the body only through the vtable, so the
// dispatch is kept even though the body is now written.
bool RaShader::slot04()
{
    void** const vtbl = *reinterpret_cast<void***>(this);
    return reinterpret_cast<unsigned char (__thiscall*)(void*)>(vtbl[1])(this) != 0;
}


// Loads "shaders/rashader" + lowercase name + ".fx"; the prefix has no trailing slash.
// Retains initialization of the unused mod-prefix static.

void* RaShader::loadEffect()
{
    // unk_1023F3B4 / unk_1023F398 / unk_1023F37C.  The shipped guards are three bits of
    // dword_1023F3D0 plus an atexit() per string; a function-local static is the same lazy
    // construct-once with the same lifetime, and the destructor registration differs only in which
    // mechanism runs it.
    static const std::string s_prefix("shaders/rashader");
    static const std::string s_modPrefix("mods/bf2/");      // constructed, never read
    static const std::string s_extension(".fx");
    (void)s_modPrefix;

    // `s_prefix + m_name + s_extension`.  MSVC expanded that expression into four extra
    // copy-constructed temporaries in the shipped body; the bytes it produces are these.
    std::string path(s_prefix);
    path += m_name;
    path += s_extension;

    return effectManagerGetEffect(path);                     // sub_10035900 on dword_1023D954
}

// PE 0x1004B4E0, slot +0x04: load the effect, choose a technique, measure its shader
// model with an empty pass, then rebuild vertex elements and parameter bindings.
// OnResetDevice runs before technique validation; retail calls GetPass, not SetTechnique.
// Keep the unchecked 16 KiB shader buffer, name-as-D3DXHANDLE lookup and all five
// registry probes: later hits overwrite earlier ones; unknown names keep block/offset 0.
bool RaShader::build()
{
    // -- 1. the effect
    ID3DXEffect* const effect = static_cast<ID3DXEffect*>(loadEffect());
    m_effect      = effect;                                              // +0x16C
    m_buildSerial = -1;                                                  // +0x174
    if (!effect)
        return false;

    m_byte134 = 1;                                                       // +0x134

    // -- 2. the technique
    m_technique = ::renddx9abi::d3dxHandleValue(effect->GetTechniqueByName("defaultTechnique"));
    if (!m_technique)
    {
        D3DXHANDLE next = ::renddx9abi::d3dxHandle(m_technique);
        effect->FindNextValidTechnique(0, &next);
        m_technique = ::renddx9abi::d3dxHandleValue(next);
    }

    effect->OnResetDevice();

    if (!m_technique)
        return false;

    // +0x38 - GetPass(technique, 0).  The answer is discarded; see the note above.
    effect->GetPass(::renddx9abi::d3dxHandle(m_technique), 0);

    // -- 3. the bound pixel-shader model
    stateManagerPush();
    {
        unsigned int passes = 0;
        effect->Begin(&passes, 7);
        effect->BeginPass(0);
        effect->EndPass();
        effect->End();
    }

    int shaderModel = 0;
    if (IDirect3DPixelShader9* const pixelShader =
            static_cast<IDirect3DPixelShader9*>(stateManagerCurrentPixelShader()))
    {
#if defined(__APPLE__) || defined(BF2_LINUX_CLIENT)
        // [CHOSEN, not recovered] D3D shader tokens are 32-bit even on LP64.
        DWORD function[16384 / sizeof(DWORD)];
#else
        unsigned long function[16384 / sizeof(unsigned long)];
#endif
        UINT          size = 0;
        pixelShader->GetFunction(0, &size);
        pixelShader->GetFunction(function, &size);
        shaderModel = static_cast<int>((::D3DXGetShaderVersion(function) >> 8) & 0xFFu);
    }
    stateManagerPop();

    // Elements are borrowed pointers, so emptying the vector releases nothing else.
    m_requiredVertexElements.clear();

    const D3DXHANDLE required = effect->GetParameterByName(0, "reqVertexElement");
    if (required)
    {
        D3DXPARAMETER_DESC requiredDesc;
        effect->GetParameterDesc(required, &requiredDesc);

        for (unsigned int i = 0; i < requiredDesc.Elements; ++i)
        {
            const D3DXHANDLE element = effect->GetParameterElement(required, i);
            const char* value = 0;
            effect->GetString(element, &value);

            int index = -1;
            {
                const std::string wanted(value);
                index = raFindString(m_vertexElementNames, wanted);
            }
            if (index != -1)
            {
                raPushDescriptor(m_requiredVertexElements, m_vertexElementDescriptors[index]);
            }
        }
    }

    // -- 5a. drop the previous binding, all fifteen vectors (each element's name string with it)
    for (int slot = 0; slot < 5; ++slot)
    {
        m_instanceParameters[slot].clear();
        m_globalParameters[slot].clear();
        m_templateParameters[slot].clear();
    }

    // -- 5b. re-bind
    // The shipped body builds a local vector<std::string> of the three struct names and walks it;
    // the order it pushes them in is Instance, Template, Global, and that is the order the effect is
    // interrogated in.
    std::vector<std::string> blockNames;
    { const std::string n("InstanceParameters"); raPushName(blockNames, n); }
    { const std::string n("TemplateParameters"); raPushName(blockNames, n); }
    { const std::string n("GlobalParameters");   raPushName(blockNames, n); }

    for (std::vector<std::string>::const_iterator cursor = blockNames.begin();
         cursor != blockNames.end(); ++cursor)
    {
        const std::string& blockName = *cursor;

        const D3DXHANDLE block = effect->GetParameterByName(0, blockName.c_str());
        if (!block)
            continue;

        // case-insensitive, AND NOT else-if.  Three independent _stricmp tests against the same
        // three literals the vector holds, so the target can only be one of the three - but nothing
        // guards the case where it is none, and the shipped body would then index off address zero.
        // The missing guard is preserved.
        std::vector<RaBoundParameter>* scope = 0;
        if (!::_stricmp(blockName.c_str(), "InstanceParameters")) scope = m_instanceParameters;
        if (!::_stricmp(blockName.c_str(), "TemplateParameters")) scope = m_templateParameters;
        if (!::_stricmp(blockName.c_str(), "GlobalParameters"))   scope = m_globalParameters;

        D3DXPARAMETER_DESC blockDesc;
        effect->GetParameterDesc(block, &blockDesc);

        for (unsigned int member = 0; member < blockDesc.Elements; ++member)
        {
            const D3DXHANDLE element = effect->GetParameterElement(block, member);
            const char* memberName = 0;
            effect->GetString(element, &memberName);

            // Initialize only the handle, descriptor's first word, and offset.
            RaBoundParameter record;                    // record.name default-constructs to ""
            unsigned int     blockIndex = 0;
            record.handle    = 0;
            record.desc.Name = 0;
            record.offset    = 0;

            record.handle =
                ::renddx9abi::d3dxHandleValue(effect->GetParameterByName(0, memberName));
            if (!record.handle)
            {
                // RaShader.cpp:410, severity 6, empty channel.  The shipped diagnostic goes through
                // the unread debug-stream family (sub_10074300 / sub_10074690 and the ~4 KB of
                // std::ostream machinery behind them); this image renders every recovered diagnostic
                // through its own log instead - see Texture.cpp:484 and RaShaderPermutator.cpp:81
                // for the precedent.  The text and the operand order are the shipped ones.
                ::renddx9abi::logf(
                    "RaShader.cpp:410: Required .fx parameter %s in %s didn't match any parameter "
                    "declared in the effect: %s",
                    memberName ? memberName : "(null)", blockName.c_str(), m_name.c_str());
            }
            else
            {
                record.name = memberName;

                // THE name IS passed AS THE handle.  See the note above the body.
                effect->GetParameterDesc(memberName, &record.desc);

                // The five probes, in the shipped order.  The index each one assigns is its block's
                // slot inside the scope array; see RaShader.h.
                raProbeRegistry(raMaterialParameterNames(),         0, memberName, shaderModel,
                                record, blockIndex);   // unk_1023E7B0
                raProbeRegistry(g_raLightingNames,                  3, memberName, shaderModel,
                                record, blockIndex);   // unk_1023E790
                raProbeRegistry(g_raObjectNames,                    1, memberName, shaderModel,
                                record, blockIndex);   // unk_1023E7D0
                raProbeRegistry(raShaderConstantsParameterNames(),  2, memberName, shaderModel,
                                record, blockIndex);   // unk_1023DDC0
                raProbeRegistry(g_raLightArrayNames,                4, memberName, shaderModel,
                                record, blockIndex);   // unk_1023E770

                // `ecx = scope + blockIndex * 16` - written as the byte arithmetic the image does,
                // so that a null `scope` faults the way the shipped body would instead of being
                // folded away as undefined array indexing.
                std::vector<RaBoundParameter>* const target =
                    reinterpret_cast<std::vector<RaBoundParameter>*>(
                        reinterpret_cast<char*>(scope)
                        + blockIndex * sizeof(std::vector<RaBoundParameter>));
                target->push_back(record);
            }
        }
    }

    // Publish the built flag and serial before the local vector is destroyed on return.
    m_built       = 1;                                                   // +0x170
    m_buildSerial = static_cast<int>(g_raShaderBuildSerial++);           // dword_1023F078

    return true;
}


// sub_10041C70, find-or-create.

RaShader* findOrCreateShader(RaShaderTable* table, const std::string& name, bool skipFileCheck)
{
    std::string lowered = getLowerCase(name);                          // sub_10074E80

    // sub_101C0AD0 is lower_bound on the map at +0x88; the caller then applies the second half of
    // std::map::find by hand - "not end, and not (key < node->key)".  std::map::find is that pair.
    const std::map<std::string, RaShader*>::const_iterator found = table->shaders.find(lowered);
    if (found != table->shaders.end())
        return found->second;

    if (!skipFileCheck)
    {
        // The name supplies the separator after "shaders/rashader".
        std::string path("shaders/rashader");
        path += lowered;
        path += ".fx";
        if (!fileManagerResolves(path))
            return 0;
    }

    // One 0x2B0 render queue per shader, named after it (sub_1005F320(0x2B0) + sub_1003B330), then
    // its +0x08 draw mode forced to 1.

    // Queue creation is not null-checked before setting its flag.
    void* const queue = renderQueueCreateNamed(lowered);
    renderQueueSetDrawMode(queue, 1u);

    // sub_10075110 against "pointlight", then push_back into ONE of the two collections.
    {
        const std::string needle("pointlight");
        std::vector<void*>& collection = raContainsInsensitive(lowered, needle)
            ? table->pointLightQueues      // +0xA4
            : table->worldQueues;          // +0x94
        collection.push_back(queue);
    }

    void* const storage = ::renddx9abi::engineAlloc(sizeof(RaShader));   // sub_1005F320(0x178)
    RaShader* shader = 0;
    if (storage)
        shader = new (storage) RaShader(lowered, queue);

    // sub_10043600 - map::insert(value_type(lowered, shader)).  The shipped body builds the pair
    // through three copy-constructed temporaries; the observable result is one node keyed by the
    // lowered name whose value is the shader.  The find above guarantees the key is new.
    table->shaders.insert(std::make_pair(lowered, shader));

    // Creation tests the renderer base's [UNRESOLVED] flag at +0x102;
    // lookup of an existing shader instead tests that shader's built flag.
    if (!readBoolSetting("GSDeferredShaderPermutation", false))
    {
        const RendDX9Base* const base = static_cast<const RendDX9Base*>(g_rendererBase);
        if (base && base->flag102 == 0)                          // +0x102
        {
            if (shader)
                shader->slot04();
        }
    }

    return shader;
}


// sub_10041F20, the outer entry.

RaShader* getShader(RaShaderTable* table, const std::string& name, bool skipFileCheck)
{
    std::string lowered = getLowerCase(name);                          // sub_10074E80

    // Empty names and failed creation return the default shader.
    RaShader* result = table->defaultShader;                    // +0x84

    if (!lowered.empty())                                       // std::operator!=(lowered, "")
    {
        // sub_10036410 - the map's own find on the 0x88 map, compared against the +0x8C end.
        const std::map<std::string, RaShader*>::const_iterator node =
            table->shaders.find(lowered);
        if (node == table->shaders.end())
        {
            // Preserve the repeated lookup after the successful creation test.
            if (findOrCreateShader(table, lowered, skipFileCheck))
                result = findOrCreateShader(table, lowered, skipFileCheck);
        }
        else
        {
            result = node->second;

            // The found arm's gate: the setting, then the shader's own byte at +0x170.
            if (!readBoolSetting("GSDeferredShaderPermutation", false))
            {
                if (result && result->m_built == 0)
                    result->slot04();
            }
        }
    }

    return result;
}

} // namespace Ra
} // namespace dx9rend
} // namespace hfe
} // namespace dice

#endif // BF2_IMAGE_RENDDX9
