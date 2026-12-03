// rend-rewrite M6.17: the shader manager, its effects and the Ra effect manager of the Vulkan build.
// Retail layer (README, Rules; decision 12).
//
// The Vulkan flavour replaces RendDX9/ShaderManager.cpp, Effect.cpp, DiceEffect.cpp,
// FXParameter.cpp and Ra/EffectManager.cpp with this unit. Every draw is native, so no retail
// effect is ever compiled; what the engine still asks of them is answered here:
//
// - shaderManagerGetEffect hands out an effect that holds only its name, cached by the same key
//   retail uses (lowered, '/'-separated, without the mod prefix), with the references retail
//   counts: one for the cache, one for the caller.
// - Parameter handles are retail's own (RendDX9/ShaderParameterShared.inc): every handle holds the
//   process-wide default owner, as on a retail effect before its compiled effect is bound, so a
//   value set through one is dropped. The 2D halves (M6.15) take their values at their own seams.
// - Techniques are records made on first use by name, so every name the callers look up exists
//   and keeps one stable record (Swiff and the fonts key their draws on those records).
// - Beginning an effect draws nothing: it logs once per effect and answers no passes. The compiled
//   effect behind it (effectD3dxHandle) does not exist; reaching it stops.
// - The effect manager has no shaders to build, its defines feed no compiler, and device loss and
//   reset have nothing to restore.
// - The debug and editor drawers make no D3DX geometry; each reports once (debugDrawingRefused).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/ModuleCommon.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/ShaderParameter.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <new>
#include <set>
#include <string>

namespace dice {
namespace hfe {
namespace dx9rend {

extern IBase* g_Renderer;   // BF2Render.cpp
extern void* g_shaderManager;

#include "../../BF2/RendDX9/ShaderParameterShared.inc"

namespace {

void logOnce(const char* what, const std::string& name)
{
    static std::set<std::string> logged;
    if (!logged.insert(std::string(what) + name).second)
        return;
    std::fprintf(stderr, "[rend-vk] effects: %s '%s' (logged once)\n", what, name.c_str());
}

// The cache key retail's getEffect builds: lowered, '/'-separated, without a leading
// "mods/<mod>/".
std::string effectKey(const char* rawPath)
{
    std::string key(rawPath ? rawPath : "");
    for (std::string::iterator c = key.begin(); c != key.end(); ++c)
    {
        if (*c == '\\')
            *c = '/';
        else if (*c >= 'A' && *c <= 'Z')
            *c = static_cast<char>(*c - 'A' + 'a');
    }
    if (key.compare(0, 5, "mods/") == 0)
    {
        const std::string::size_type slash = key.find('/', 5);
        if (slash != std::string::npos)
            key.erase(0, slash + 1);
    }
    return key;
}

extern void* const kEffectVtable[4];

} // anonymous namespace

// A technique as the callers see it: an opaque record, one per name.
struct EffectTechnique
{
    std::string name;
};

// An effect of the Vulkan build: its name, its parameter handles and its technique records. The
// first member is the IBase table the callers reach through slot +0x00 (AddRef) and +0x08
// (Release), as on retail's Effect.
class Effect
{
public:
    explicit Effect(const std::string& name)
        : m_vptr(const_cast<void**>(kEffectVtable))
        , m_refCount(1)
        , m_name(name)
        , m_current(0)
    {
        // The shared owner every handle holds, made by the first effect, as retail's constructor does.
        if (g_parameterOwner)
            g_parameterOwner->addRef();
        else
        {
            void* const storage = ::renddx9abi::engineAlloc(sizeof(DefaultParameterOwner));
            g_parameterOwner = storage ? new (storage) DefaultParameterOwner() : 0;
        }
    }

    ~Effect()
    {
        if (g_parameterOwner && !g_parameterOwner->release())
            g_parameterOwner = 0;
        for (std::map<std::string, ShaderParameter*>::iterator node = m_parameters.begin();
             node != m_parameters.end(); ++node)
            if (node->second)
                node->second->release();
    }

    void addRef() { ++m_refCount; }
    int  getRef() const { return m_refCount; }
    int  release()
    {
        const int remaining = --m_refCount;
        if (!remaining)
        {
            this->~Effect();
            ::renddx9abi::engineFree(this);
        }
        return remaining;
    }

    const std::string& name() const { return m_name; }

    // Retail's lookup: a borrowed handle, made and cached on a miss.
    ShaderParameter* parameter(const std::string& name)
    {
        const std::map<std::string, ShaderParameter*>::const_iterator node = m_parameters.find(name);
        if (node != m_parameters.end())
            return node->second;
        void* const storage = ::renddx9abi::engineAlloc(sizeof(ShaderParameter));
        ShaderParameter* const p = storage ? new (storage) ShaderParameter(g_parameterOwner) : 0;
        m_parameters.insert(std::make_pair(name, p));
        return p;
    }

    EffectTechnique* technique(const std::string& name)
    {
        EffectTechnique& record = m_techniques[name];
        record.name = name;
        return &record;
    }

    void select(EffectTechnique* technique) { m_current = technique; }

private:
    void*                                   m_vptr;
    int                                     m_refCount;
    std::string                             m_name;
    std::map<std::string, ShaderParameter*> m_parameters;
    std::map<std::string, EffectTechnique>  m_techniques;   // node addresses stay put
    EffectTechnique*                        m_current;
};

namespace {

void RD9_THUNK effect_addRef(void* s RD9_THUNK_EDX) { static_cast<Effect*>(s)->addRef(); }
int  RD9_THUNK effect_getRef(void* s RD9_THUNK_EDX) { return static_cast<Effect*>(s)->getRef(); }
int  RD9_THUNK effect_release(void* s RD9_THUNK_EDX) { return static_cast<Effect*>(s)->release(); }
void* RD9_THUNK effect_queryInterface(void* s RD9_THUNK_EDX, unsigned int iid)
{
    return iid == RD9_IID_IBASE ? s : 0;
}

void* const kEffectVtable[4] =
{
    reinterpret_cast<void*>(&effect_addRef),          // +0x00
    reinterpret_cast<void*>(&effect_getRef),          // +0x04
    reinterpret_cast<void*>(&effect_release),         // +0x08
    reinterpret_cast<void*>(&effect_queryInterface)   // +0x0C
};

// The shader manager: the effect cache and the console's compile switches, which change nothing.
class ShaderManager : public DeviceLostResetListener
{
public:
    void onDeviceLost() override {}
    void onDeviceReset() override {}
    // The destroy broadcast releases the cache's reference, as retail's does.
    void onDeviceDestroy() override
    {
        for (std::map<std::string, Effect*>::iterator node = effects.begin(); node != effects.end(); ++node)
            node->second->release();
        effects.clear();
    }

    std::map<std::string, Effect*> effects;
    bool switches[8] = {};
};

ShaderManager* manager() { return static_cast<ShaderManager*>(g_shaderManager); }

} // anonymous namespace

void* g_shaderManager = 0;

bool createShaderManager(void*, IDirect3DDevice9*)
{
    g_shaderManager = new ShaderManager();
    return true;
}

void* shaderManagerDeviceLostListener()
{
    return g_shaderManager ? static_cast<DeviceLostResetListener*>(manager()) : 0;
}

bool shaderManagerInit(void*) { return true; }
bool shaderManagerShutdown() { return true; }

void destroyShaderManager()
{
    delete manager();
    g_shaderManager = 0;
}

// The defines feed only the effect compiler, which the Vulkan build does not have.
void updateShaderDefines(void*, void*) {}

void* shaderManagerGetEffect(void* shaderManager, const char* rawPath)
{
    ShaderManager* const sm = static_cast<ShaderManager*>(shaderManager);
    const std::string key = effectKey(rawPath);
    const std::map<std::string, Effect*>::iterator hit = sm->effects.find(key);
    if (hit != sm->effects.end())
    {
        hit->second->addRef();
        return hit->second;
    }
    void* const storage = ::renddx9abi::engineAlloc(sizeof(Effect));
    Effect* const effect = new (storage) Effect(key);
    effect->addRef();   // the cache's reference and the caller's
    sm->effects[key] = effect;
    return effect;
}

void shaderManagerReloadAllEffects(void*) {}
void shaderManagerConsoleReloadEffect(const std::string&) {}
void shaderManagerListEffects() {}
void shaderManagerClearEffectTextureBindings(void*) {}
void shaderManagerCommitCurrentEffects() {}

bool shaderManagerGetConsoleSwitch(int which)
{
    return manager()->switches[which < 0 || which > 7 ? 7 : which];
}

void shaderManagerSetConsoleSwitch(int which, bool on)
{
    manager()->switches[which < 0 || which > 7 ? 7 : which] = on;
}

// The device the renderer holds, as retail's renderDevice answers: null, since M6.18 there is none.
void* renderDevice()
{
    if (!g_Renderer)
        return 0;
    return reinterpret_cast<RendDX9Base*>(g_Renderer)->device;
}

// Parameter handles: an owned reference, or the borrowed one.
ShaderParameter* effectGetShaderParameterTyped(Effect* self, const std::string& name)
{
    ShaderParameter* const handle = self->parameter(name);
    handle->addRef();
    return handle;
}

void* effectGetShaderParameter(Effect* self, const std::string& name)
{
    return effectGetShaderParameterTyped(self, name);
}

ShaderParameter* effectGetShaderParameterBorrowedTyped(Effect* self, const std::string& name)
{
    return self->parameter(name);
}

void effectAddRef(Effect* effect) { effect->addRef(); }
int  effectRelease(Effect* effect) { return effect->release(); }

bool effectSetTechniqueByName(void* effect, const std::string& name)
{
    if (!effect)
        return false;
    Effect* const self = static_cast<Effect*>(effect);
    self->select(self->technique(name));
    return true;
}

bool effectHasTechnique(void*, const std::string&) { return true; }

void* effectFindTechniqueRecord(void* effect, const char* name)
{
    return effect ? static_cast<Effect*>(effect)->technique(name) : 0;
}

unsigned int effectBegin(void* effect)
{
    if (effect)
        logOnce("no draw through the retail effect", static_cast<Effect*>(effect)->name());
    return 0;
}

void effectBeginPass(void*, unsigned int) {}
void effectEnd(void*) {}
void effectBeginCurrentTechniqueStates(void*) {}
void effectEndCurrentTechniqueStates(void*) {}

void* effectD3dxHandle(void* effect)
{
    std::fprintf(stderr, "[FRONTIER] dice::hfe::dx9rend::effectD3dxHandle reached for '%s': the Vulkan "
                         "build compiles no effect\n",
                 effect ? static_cast<Effect*>(effect)->name().c_str() : "(null)");
    std::fflush(stderr);
    std::abort();
}

// The debug and editor drawers' refusal: once per drawer.
void debugDrawingRefused(const char* drawer)
{
    logOnce("debug drawing is not part of the Vulkan build; refused for", drawer);
}

// No metashader is read (decision 12): the mesh templates' technique masks keep every bit.
Ra::MetaFx* effectManagerGetMetaFx(const std::string&) { return 0; }

void effectManagerSetShowChannel(unsigned int) {}
void effectManagerRebuildShaderDefines() {}

namespace Ra {

namespace {

// The effect manager: the shader-model flag the video options set, and a listener with nothing to
// restore.
class EffectManager : public DeviceLostResetListener
{
public:
    void onDeviceLost() override {}
    void onDeviceReset() override {}
    void onDeviceDestroy() override {}

    unsigned char flag40 = 0;
};

} // anonymous namespace

void* g_effectManager = 0;
// SwiffRender's flag (retail sets it when a Ra shader first compiles; none does here).
unsigned char g_anyEffectCompiled = 0;

bool createEffectManager(IDirect3DDevice9*, bool)
{
    g_effectManager = new EffectManager();
    return true;
}

void* effectManagerDeviceLostListener()
{
    return g_effectManager ? static_cast<DeviceLostResetListener*>(static_cast<EffectManager*>(g_effectManager)) : 0;
}

void destroyEffectManager()
{
    delete static_cast<EffectManager*>(g_effectManager);
    g_effectManager = 0;
}

void effectManagerSetFlag40(unsigned char value)
{
    static_cast<EffectManager*>(g_effectManager)->flag40 = value;
}

void effectManagerResetEffects() {}

} // namespace Ra

} // namespace dx9rend
} // namespace hfe
} // namespace dice
