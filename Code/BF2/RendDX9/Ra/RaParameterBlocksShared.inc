// The Ra parameter blocks: the value holders, the lighting, object and light-array parameter
// blocks the mesh renderers keep per instance, and the shared vertex-element descriptors. CPU data
// only. Moved unchanged out of Ra/RaShader.cpp (rend-rewrite M6.17) so the Vulkan build, which has
// no Ra shaders (Code/RendVk/Adapter/RaShaders.cpp), builds the same bodies. Included inside
// namespace dice::hfe::dx9rend::Ra by both.

namespace {


void RD9_THUNK raLightingListenerNullsub(void* self RD9_THUNK_EDX);

// PE table 0x101E2210: three copies of the shipped no-op at 0x10037D40.
void* const kRaHolderVtable[3] =
{
    reinterpret_cast<void*>(&raLightingListenerNullsub),
    reinterpret_cast<void*>(&raLightingListenerNullsub),
    reinterpret_cast<void*>(&raLightingListenerNullsub)
};

void* raHolder() { return const_cast<void*>(static_cast<const void*>(kRaHolderVtable)); }


// Releases lighting texture references on device loss so default-pool resources can reset.
// The next draw binds new textures; reset itself does not recreate them.

// PE 0x10043ED0.
void RD9_THUNK raLightingOnDeviceLost(void* self RD9_THUNK_EDX)
{
    RaLightingParameters* const p = static_cast<RaLightingParameters*>(self);
    if (p->terrainLightMap.value)
    {
        static_cast<IUnknown*>(p->terrainLightMap.value)->Release();       // [eax+8]
        p->terrainLightMap.value = 0;
    }
    if (p->lightMap.value)
    {
        static_cast<IUnknown*>(p->lightMap.value)->Release();
        p->lightMap.value = 0;
    }
}

void RD9_THUNK raLightingListenerNullsub(void* RD9_THUNK_EDX)
{
    // 0x10037D40 - `ret`, empty in the original too.
}

// Destroys lighting parameters and frees storage when flags bit zero is set.
void* RD9_THUNK raLightingScalarDeletingDtor(void* self RD9_THUNK_EDX, unsigned int flags)
{
    raLightingParametersDestroy(self);
    if (flags & 1u)
        ::renddx9abi::engineFree(self);
    return self;
}

void* const kRaLightingParametersVtable[4] =
{
    reinterpret_cast<void*>(&raLightingOnDeviceLost),       // +0x00
    reinterpret_cast<void*>(&raLightingListenerNullsub),    // +0x04
    reinterpret_cast<void*>(&raLightingListenerNullsub),    // +0x08
    reinterpret_cast<void*>(&raLightingScalarDeletingDtor), // +0x0C
};

void* raLightingParametersVtable()
{
    return const_cast<void*>(static_cast<const void*>(kRaLightingParametersVtable));
}

// Clears the destination before copying sixteen floats, preserving the original operation order.
void raMat4Assign(float* destination, const float* source)
{
    for (int i = 0; i < 16; ++i)
        destination[i] = 0.0f;
    for (int i = 0; i < 16; ++i)
        destination[i] = source[i];
}

void raMat4Identity(float* m)
{
    // The stack image sub_10045240 and sub_100458E0 build before each call: four 1.0f corners with
    // three memset-zeroed runs of four between them.
    for (int i = 0; i < 16; ++i)
        m[i] = 0.0f;
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

// Four {offsets, names} vector pairs on a 0x20 stride; this file owns three of them (the fourth,
// 0x1023E7B0/0x1023E7C0, belongs to the material block in Geom/StaticMeshMaterial.cpp and is NOT
// redefined here).  The guard every tail uses is "the OFFSET vector is still empty"; the names
// vector is never consulted.
// The offset registries hold each named holder's byte offset inside its block; every block keeps
// its registry's address at the word after its vptr (RaShader::applyParameterVector).

std::vector<int>          g_raLightArrayOffsets;                    // unk_1023E770
std::vector<std::string> g_raLightArrayNames;                      // dword_1023E780
std::vector<int>          g_raLightingOffsets;                      // unk_1023E790
std::vector<std::string> g_raLightingNames;                        // dword_1023E7A0
std::vector<int>          g_raObjectOffsets;                        // unk_1023E7D0
std::vector<std::string> g_raObjectNames;                          // dword_1023E7E0

struct RaParameterName { const char* name; int offset; };

// Register while offsets is empty, including when it has reserved but unused capacity.
void raRegisterNames(std::vector<int>& offsets, std::vector<std::string>& names,
                     const RaParameterName* table, unsigned int count)
{
    if (!offsets.empty())
        return;

    for (unsigned int i = 0; i < count; ++i)
    {
        // Each iteration builds the std::string, pushes it, pushes the offset, and destroys the
        // string - in that order, which is why the temporary is scoped this tightly.
        std::string name(table[i].name);
        names.push_back(name);
        offsets.push_back(table[i].offset);
    }
}


// Registry of shader-visible lighting-block parameter offsets. The retail offsets are the
// RaShader.h member comments (28, 36, 44, 64, 76, 96, 164, 184, 204, 224, 244).

#define RA_LIGHTING_OFFSET(member) static_cast<int>(offsetof(RaLightingParameters, member))
const RaParameterName kRaLightingNames[11] =
{
    { "TerrainLightMap",     RA_LIGHTING_OFFSET(terrainLightMap)     },
    { "LightMap",            RA_LIGHTING_OFFSET(lightMap)            },
    { "LightMapOffset",      RA_LIGHTING_OFFSET(lightMapOffset)      },
    { "MatBones",            RA_LIGHTING_OFFSET(matBones)            },
    { "OverGrowthAmbient",   RA_LIGHTING_OFFSET(overGrowthAmbient)   },
    { "ShadowViewProj",      RA_LIGHTING_OFFSET(shadowViewProj)      },
    { "ShadowViewProjArray", RA_LIGHTING_OFFSET(shadowViewProjArray) },
    { "ClampViewProjArray",  RA_LIGHTING_OFFSET(clampViewProjArray)  },
    { "ShadowPosArray",      RA_LIGHTING_OFFSET(shadowPosArray)      },
    { "ShadowSizeArray",     RA_LIGHTING_OFFSET(shadowSizeArray)     },
    { "ShadowCount",         RA_LIGHTING_OFFSET(shadowCount)         }
};
#undef RA_LIGHTING_OFFSET


// Registry of object transform, wind, and hemi-light parameter offsets. The retail offsets are
// the RaShader.h member comments (8 .. 528).

#define RA_OBJECT_OFFSET(member) static_cast<int>(offsetof(RaObjectParameters, member))
const RaParameterName kRaObjectNames[15] =
{
    { "World",               RA_OBJECT_OFFSET(world)               },
    { "ViewProjection",      RA_OBJECT_OFFSET(viewProjection)      },
    { "WorldViewProjection", RA_OBJECT_OFFSET(worldViewProjection) },
    { "ShadowProjMat",       RA_OBJECT_OFFSET(shadowProjMat)       },
    { "ShadowOccProjMat",    RA_OBJECT_OFFSET(shadowOccProjMat)    },
    { "ShadowTrapMat",       RA_OBJECT_OFFSET(shadowTrapMat)       },
    { "GeomBones",           RA_OBJECT_OFFSET(geomBones)           },
    { "Transparency",        RA_OBJECT_OFFSET(transparency)        },
    { "ObjectSpaceCamPos",   RA_OBJECT_OFFSET(objectSpaceCamPos)   },
    { "WindSpeed",           RA_OBJECT_OFFSET(windSpeed)           },
    { "WindDir",             RA_OBJECT_OFFSET(windDir)             },
    { "UserData",            RA_OBJECT_OFFSET(userData)            },
    { "HeightOverTerrain",   RA_OBJECT_OFFSET(heightOverTerrain)   },
    { "HemiMapSkyColor",     RA_OBJECT_OFFSET(hemiMapSkyColor)     },
    { "ObjectSpaceWorldUp",  RA_OBJECT_OFFSET(objectSpaceWorldUp)  }
};
#undef RA_OBJECT_OFFSET


// Registry for the light-array parameter block and its lazy resolver (retail offsets 8 and 16).

const RaParameterName kRaLightArrayNames[2] =
{
    { "Lights",    static_cast<int>(offsetof(RaLightArrayParameters, lights))       },
    { "Lights_1X", static_cast<int>(offsetof(RaLightArrayParameters, lights1xVptr)) }
};


} // anonymous namespace


// Parameter-holder slot 0 applies a value and returns its HRESULT. Holders with
// virtual destruction put their scalar deleting destructor at slot 1.

namespace {

// The value after the holder's binder-table pointer (+0x04 on x86).
inline unsigned char* holderPayload(void* self)
{
    return static_cast<unsigned char*>(self) + sizeof(void*);
}

// off_101E1480 slot 0 - sub_10037E20: SetVector(handle, &value).
int RD9_THUNK raApplyVec4(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetVector(
        ::renddx9abi::d3dxHandle(handle),
        reinterpret_cast<const D3DXVECTOR4*>(holderPayload(self))));
}

// off_101E1488 slot 0 - sub_10037E40: SetTexture(handle, value) - the value IS the D3D base texture.
int RD9_THUNK raApplyTexture(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetTexture(
        ::renddx9abi::d3dxHandle(handle),
        *reinterpret_cast<IDirect3DBaseTexture9**>(holderPayload(self))));
}

// off_101E148C slot 0 - sub_1003A170: SetFloat(handle, value).
int RD9_THUNK raApplyFloat(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetFloat(
        ::renddx9abi::d3dxHandle(handle), *reinterpret_cast<const float*>(holderPayload(self))));
}

// off_101E1494 slot 0 - sub_1003A1A0: SetFloatArray(handle, value, 3).
int RD9_THUNK raApplyVec3(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetFloatArray(
        ::renddx9abi::d3dxHandle(handle), reinterpret_cast<const float*>(holderPayload(self)), 3u));
}

// off_101E149C slot 0 - sub_1003A1C0: SetFloatArray(handle, value, 2).  This is the table the
// material block installs at its +0x140 ("NormalUnpack"), so that holder is a TWO-float one.
int RD9_THUNK raApplyVec2(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetFloatArray(
        ::renddx9abi::d3dxHandle(handle), reinterpret_cast<const float*>(holderPayload(self)), 2u));
}

// off_101E14A8 slot 0 - sub_1003A1E0: SetInt(handle, value).
int RD9_THUNK raApplyInt(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetInt(
        ::renddx9abi::d3dxHandle(handle), *reinterpret_cast<const int*>(holderPayload(self))));
}

// off_101E14BC slot 0 - sub_1003A140: nothing (and 0) for a null texture, else SetTexture(handle,
// sub_10014930(texture)) - the engine texture's D3D base object.
int RD9_THUNK raApplyEngineTexture(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    EngineTexture* const texture = *reinterpret_cast<EngineTexture**>(holderPayload(self));
    if (!texture)
        return 0;
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetTexture(
        ::renddx9abi::d3dxHandle(handle), texture->baseTexture));
}

// off_101E1E78 slot 0 - sub_10046580: SetBool(handle, byte).
int RD9_THUNK raApplyBool(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetBool(
        ::renddx9abi::d3dxHandle(handle), static_cast<BOOL>(*holderPayload(self))));
}

// off_101E1E80 slot 0 - sub_100465A0 -> sub_100465C0: SetVector(handle, {f, f, f, f}).
// PE 0x100465C0: the SetVector helper is inlined in this holder adapter.
int RD9_THUNK raApplyFloatSplat(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    const float f = *reinterpret_cast<const float*>(holderPayload(self));
    const float splat[4] = { f, f, f, f };
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetVector(
        ::renddx9abi::d3dxHandle(handle), reinterpret_cast<const D3DXVECTOR4*>(splat)));
}

// off_101E1E88 slot 0 - sub_10046450.  The holder is {vptr, lightsHolder, resolver}: the resolver
// (raLightArrayUpdate) runs with ecx = &lightsHolder->value and answers the record handed to
// SetValue(handle, record, 68).
int RD9_THUNK raApplyLightRecordResolved(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    typedef void* (__thiscall* ResolveFn)(void*);
    void** const words = static_cast<void**>(self);
    void* const record = reinterpret_cast<ResolveFn>(words[2])(
        static_cast<unsigned char*>(words[1]) + offsetof(RaParamRef, value));   // +0x04
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetValue(
        ::renddx9abi::d3dxHandle(handle), record, 68u));
}

// off_101E1E8C slot 0 - sub_100465F0: SetMatrixPointerArray(handle, pointers, count), the pair's
// +0x04 and +0x08.
int RD9_THUNK raApplyMatrixPointerArray(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    const RaParamPair* const pair = static_cast<const RaParamPair*>(self);
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetMatrixPointerArray(
        ::renddx9abi::d3dxHandle(handle), reinterpret_cast<const D3DXMATRIX**>(pair->a), pair->b));
}

// off_101E1E94 slot 0 - sub_10046620: SetMatrix(handle, &value).
int RD9_THUNK raApplyMat4(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetMatrix(
        ::renddx9abi::d3dxHandle(handle),
        reinterpret_cast<const D3DXMATRIX*>(holderPayload(self))));
}

// off_101E1E9C slot 0 - sub_100469F0 -> sub_10046A10: SetValue(handle, bytes, count), and
// SetValue(handle, 0, 0) for an empty vector - the call is made either way.
// PE 0x10046A10: the SetValue helper is inlined in this holder adapter.
int RD9_THUNK raApplyBytes(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    const std::vector<unsigned char>& v = static_cast<const RaParamVector*>(self)->value;
    if (v.data())
        return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetValue(
            ::renddx9abi::d3dxHandle(handle), v.data(),
            static_cast<unsigned int>(v.size())));
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetValue(
        ::renddx9abi::d3dxHandle(handle), 0, 0u));
}

// off_101E1EA4 slot 0 - sub_10046BC0: SetMatrixArray(handle, first, bytes / 64) (sub_10046410).
int RD9_THUNK raApplyMat4Array(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    const std::vector<unsigned char>& v = static_cast<const RaParamVector*>(self)->value;
    const unsigned int count = static_cast<unsigned int>(v.size()) >> 6;
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetMatrixArray(
        ::renddx9abi::d3dxHandle(handle), reinterpret_cast<const D3DXMATRIX*>(v.data()), count));
}

// off_101E1EAC slot 0 - sub_10046BF0: SetVectorArray(handle, first, bytes / 16) (sub_10046430).
int RD9_THUNK raApplyVec4Array(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    const std::vector<unsigned char>& v = static_cast<const RaParamVector*>(self)->value;
    const unsigned int count = static_cast<unsigned int>(v.size()) >> 4;
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetVectorArray(
        ::renddx9abi::d3dxHandle(handle), reinterpret_cast<const D3DXVECTOR4*>(v.data()), count));
}

// off_101DD3FC slot 0 - sub_1000BE00: SetValue(handle, pointer, 68) - the pointed-at RaLightRecord.
int RD9_THUNK raApplyLightRecordPointer(void* self RD9_THUNK_EDX, void* effect, void* handle)
{
    return static_cast<int>(static_cast<ID3DXEffect*>(effect)->SetValue(
        ::renddx9abi::d3dxHandle(handle), *reinterpret_cast<void**>(holderPayload(self)), 68u));
}

#define RD9_RA_HOLDER_TABLE(name, apply, destroy)                        \
    void* RD9_THUNK destroy(void* self RD9_THUNK_EDX, unsigned int flags); \
    void* const name[2] =                                               \
    { reinterpret_cast<void*>(&apply), reinterpret_cast<void*>(&destroy) }

RD9_RA_HOLDER_TABLE(kRaHolderVec4Vtable,               raApplyVec4,               raDeleteVec4);
RD9_RA_HOLDER_TABLE(kRaHolderFloatVtable,              raApplyFloat,              raDeleteFloat);
RD9_RA_HOLDER_TABLE(kRaHolderVec3Vtable,               raApplyVec3,               raDeleteVec3);
RD9_RA_HOLDER_TABLE(kRaHolderVec2Vtable,               raApplyVec2,               raDeleteVec2);
RD9_RA_HOLDER_TABLE(kRaHolderIntVtable,                raApplyInt,                raDeleteInt);
RD9_RA_HOLDER_TABLE(kRaHolderBoolVtable,               raApplyBool,               raDeleteBool);
RD9_RA_HOLDER_TABLE(kRaHolderFloatSplatVtable,         raApplyFloatSplat,         raDeleteFloatSplat);
RD9_RA_HOLDER_TABLE(kRaHolderMatrixPointerArrayVtable, raApplyMatrixPointerArray, raDeleteMatrixPointerArray);
RD9_RA_HOLDER_TABLE(kRaHolderMat4Vtable,               raApplyMat4,               raDeleteMat4);
RD9_RA_HOLDER_TABLE(kRaHolderBytesVtable,              raApplyBytes,              raDeleteBytes);
RD9_RA_HOLDER_TABLE(kRaHolderMat4ArrayVtable,          raApplyMat4Array,          raDeleteMat4Array);
RD9_RA_HOLDER_TABLE(kRaHolderVec4ArrayVtable,          raApplyVec4Array,          raDeleteVec4Array);
RD9_RA_HOLDER_TABLE(kRaHolderLightRecordPointerVtable, raApplyLightRecordPointer, raDeleteLightRecordPointer);

// PE 0x101E1488 / 0x101E14BC / 0x101E1E88: apply-only tables.
void* const kRaHolderTextureVtable[1] = { reinterpret_cast<void*>(&raApplyTexture) };
void* const kRaHolderEngineTextureVtable[1] = { reinterpret_cast<void*>(&raApplyEngineTexture) };
void* const kRaHolderLightRecordResolvedVtable[1] = { reinterpret_cast<void*>(&raApplyLightRecordResolved) };

#undef RD9_RA_HOLDER_TABLE

inline void* holderTable(void* const* table)
{
    return const_cast<void*>(static_cast<const void*>(table));
}

#define RD9_RA_SCALAR_DTOR(name, table)                                 \
    void* RD9_THUNK name(void* self RD9_THUNK_EDX, unsigned int flags)   \
    {                                                                  \
        *static_cast<void**>(self) = holderTable(table);                \
        if (flags & 1u) ::renddx9abi::engineFree(self);                  \
        return self;                                                   \
    }

// PE 0x10037E60
RD9_RA_SCALAR_DTOR(raDeleteVec4, kRaHolderVec4Vtable)
// PE 0x1003A080
RD9_RA_SCALAR_DTOR(raDeleteFloat, kRaHolderFloatVtable)
// PE 0x1003A0B0
RD9_RA_SCALAR_DTOR(raDeleteVec3, kRaHolderVec3Vtable)
// PE 0x1003A0E0
RD9_RA_SCALAR_DTOR(raDeleteVec2, kRaHolderVec2Vtable)
// PE 0x1003A110
RD9_RA_SCALAR_DTOR(raDeleteInt, kRaHolderIntVtable)
// PE 0x10046480
RD9_RA_SCALAR_DTOR(raDeleteBool, kRaHolderBoolVtable)
// PE 0x100464B0
RD9_RA_SCALAR_DTOR(raDeleteFloatSplat, kRaHolderFloatSplatVtable)
// PE 0x100464E0
RD9_RA_SCALAR_DTOR(raDeleteMatrixPointerArray, kRaHolderMatrixPointerArrayVtable)
// PE 0x10046510
RD9_RA_SCALAR_DTOR(raDeleteMat4, kRaHolderMat4Vtable)
// PE 0x1000BD50
RD9_RA_SCALAR_DTOR(raDeleteLightRecordPointer, kRaHolderLightRecordPointerVtable)

#undef RD9_RA_SCALAR_DTOR

#define RD9_RA_VECTOR_DTOR(name, table)                                  \
    void* RD9_THUNK name(void* self RD9_THUNK_EDX, unsigned int flags)    \
    {                                                                   \
        RaParamVector* const holder = static_cast<RaParamVector*>(self); \
        holder->vptr = holderTable(table);                              \
        holder->~RaParamVector();                                       \
        if (flags & 1u) ::renddx9abi::engineFree(self);                   \
        return self;                                                    \
    }

// PE 0x10046A50
RD9_RA_VECTOR_DTOR(raDeleteBytes, kRaHolderBytesVtable)
// PE 0x10046C20
RD9_RA_VECTOR_DTOR(raDeleteMat4Array, kRaHolderMat4ArrayVtable)
// PE 0x10046C70
RD9_RA_VECTOR_DTOR(raDeleteVec4Array, kRaHolderVec4ArrayVtable)

#undef RD9_RA_VECTOR_DTOR

} // anonymous namespace

void* raHolderVec4()                { return holderTable(kRaHolderVec4Vtable); }
void* raHolderTexture()             { return holderTable(kRaHolderTextureVtable); }
void* raHolderFloat()               { return holderTable(kRaHolderFloatVtable); }
void* raHolderVec3()                { return holderTable(kRaHolderVec3Vtable); }
void* raHolderVec2()                { return holderTable(kRaHolderVec2Vtable); }
void* raHolderInt()                 { return holderTable(kRaHolderIntVtable); }
void* raHolderEngineTexture()       { return holderTable(kRaHolderEngineTextureVtable); }
void* raHolderBool()                { return holderTable(kRaHolderBoolVtable); }
void* raHolderFloatSplat()          { return holderTable(kRaHolderFloatSplatVtable); }
void* raHolderLightRecordResolved() { return holderTable(kRaHolderLightRecordResolvedVtable); }
void* raHolderMatrixPointerArray()  { return holderTable(kRaHolderMatrixPointerArrayVtable); }
void* raHolderMat4()                { return holderTable(kRaHolderMat4Vtable); }
void* raHolderBytes()               { return holderTable(kRaHolderBytesVtable); }
void* raHolderMat4Array()           { return holderTable(kRaHolderMat4ArrayVtable); }
void* raHolderVec4Array()           { return holderTable(kRaHolderVec4ArrayVtable); }
void* raHolderLightRecordPointer()  { return holderTable(kRaHolderLightRecordPointerVtable); }

// Copies the selected light into shared scratch storage and halves its color/intensity words.
// Returns borrowed static storage, overwritten by the next call.
void* RD9_THUNK raLightArrayUpdate(void* lightsValue RD9_THUNK_EDX)
{
    static float s_lights1x[17] =
    {
        0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 1.0f
    };
    const float* const source = *static_cast<const float* const*>(lightsValue);
    for (int i = 0; i < 17; ++i)
        s_lights1x[i] = source[i];
    s_lights1x[6] *= 0.5f;
    s_lights1x[7] *= 0.5f;
    s_lights1x[8] *= 0.5f;
    s_lights1x[9] *= 0.5f;
    return s_lights1x;
}


// Shared vertex-element descriptors. Aliased semantic names intentionally share addresses;
// the shader constructor stores these pointers alongside its semantic-name vector.

RaVertexElementDesc g_desc_1023ED4C( 2,  1, 5, "Vtx_TBase");   // TBase2D  init 0x101CCC20
RaVertexElementDesc g_desc_1023ED74( 9,  0, 1, "Vtx_BoneWeights");   // Bone2Weights  init 0x101CD240
RaVertexElementDesc g_desc_1023ED9C( 0,  7, 0, "Vtx_PositionPacked");   // PositionPacked, PositionPacked0, PositionPacked1  init 0x101CCA70
RaVertexElementDesc g_desc_1023EDC4( 7,  7, 6, "Vtx_TangentSpacePacked16");   // TangentSpacePacked16  init 0x101CD160
RaVertexElementDesc g_desc_1023EDEC( 2,  6, 5, "Vtx_TBasePacked");   // TBasePacked2D  init 0x101CCC90
// declType 17 is D3DDECLTYPE_UNUSED and is a placeholder. Its real value is now known:
// sub_1004A270 overwrites dword_1023EE18 - which IS this descriptor's declType field, at +0x04 -
// with 14 (D3DDECLTYPE_DEC3N) when caps bit 0x80 is set, else 4 (D3DCOLOR). See the derivation
// beside raNormalUnpackConstants in Geom/StaticMeshMaterial.cpp. Renderer initialization constructs
// a temporary with this reset at PE 0x1000B405..0x1000B40B, before creating the render queues.
// [RETIRE-WHEN: RW-ra-normal-format-writer] Recover that temporary's full reset/cleanup and callers,
// then verify both packed-8 descriptor updates and the shared unpack constants before wiring it.
RaVertexElementDesc g_desc_1023EE14( 1, 17, 3, "Vtx_NormalPacked8");   // NormalPacked8  init 0x101CCB40
RaVertexElementDesc g_desc_1023EE3C( 5,  6, 5, "Vtx_TCrackPacked");   // TCrackPacked2D  init 0x101CCF30
RaVertexElementDesc g_desc_1023EE64( 6,  6, 5, "Vtx_TLightMapPacked");   // TLightMapPacked2D  init 0x101CD010
RaVertexElementDesc g_desc_1023EE8C( 3,  6, 5, "Vtx_TDetailPacked");   // TDetailPacked2D, TUVAnimationPacked2D  init 0x101CCD70
// Same placeholder, same writer: dword_1023EEB8 is this descriptor's declType (+0x04).
RaVertexElementDesc g_desc_1023EEB4( 7, 17, 6, "Vtx_TangentSpacePacked8");   // TangentSpacePacked8  init 0x101CD0F0
RaVertexElementDesc g_desc_1023EEDC( 8,  4, 2, "Vtx_BoneIdcs");   // Bone4Idcs  init 0x101CD1D0
RaVertexElementDesc g_desc_1023EF04( 0,  2, 0, "Vtx_Position");   // Position, Position0, Position1  init 0x101CCA10
RaVertexElementDesc g_desc_1023EF2C( 6,  1, 5, "Vtx_TLightMap");   // TLightMap2D  init 0x101CCFA0
RaVertexElementDesc g_desc_1023EF54( 1,  7, 3, "Vtx_NormalPacked16");   // NormalPacked16  init 0x101CCBB0
RaVertexElementDesc g_desc_1023EF7C( 1,  2, 3, "Vtx_Normal");   // Normal  init 0x101CCAD0
RaVertexElementDesc g_desc_1023EFA4( 4,  6, 5, "Vtx_TDirtPacked");   // TDirtPacked2D  init 0x101CCE50
RaVertexElementDesc g_desc_1023EFCC( 4,  1, 5, "Vtx_TDirt");   // TDirt2D  init 0x101CCDE0
RaVertexElementDesc g_desc_1023EFF4( 7,  2, 6, "Vtx_TangentSpace");   // TangentSpace  init 0x101CD080
RaVertexElementDesc g_desc_1023F01C( 3,  1, 5, "Vtx_TDetail");   // TDetail2D, TUVAnimation2D  init 0x101CCD00
RaVertexElementDesc g_desc_1023F044( 5,  1, 5, "Vtx_TCrack");   // TCrack2D  init 0x101CCEC0


// sub_10045240, PE 0x10045240.
RaLightingParameters::RaLightingParameters()
{
    RaLightingParameters* const p = this;

    p->registry = &g_raLightingOffsets;      // &unk_1023E790 - see the file header
    p->vptr     = raLightingParametersVtable();   // off_101E1EB4 - the listener table (dc_core)

    p->unnamed008.vptr = raHolderVec4();
    p->unnamed008.value[0] = 1.0f; p->unnamed008.value[1] = 1.0f;
    p->unnamed008.value[2] = 1.0f; p->unnamed008.value[3] = 1.0f;

    p->terrainLightMap.vptr  = raHolderTexture();
    p->terrainLightMap.value = 0;
    p->lightMap.vptr         = raHolderTexture();
    p->lightMap.value        = 0;

    p->lightMapOffset.vptr = raHolderVec4();
    p->lightMapOffset.value[0] = 1.0f; p->lightMapOffset.value[1] = 1.0f;
    p->lightMapOffset.value[2] = 1.0f; p->lightMapOffset.value[3] = 1.0f;

    // Initialize the value pair before publishing its holder table.
    p->matBones.a    = 0;
    p->matBones.b    = 0;
    p->matBones.vptr = raHolderMatrixPointerArray();

    p->overGrowthAmbient.vptr = raHolderVec4();
    p->overGrowthAmbient.value[0] = 1.0f; p->overGrowthAmbient.value[1] = 1.0f;
    p->overGrowthAmbient.value[2] = 1.0f; p->overGrowthAmbient.value[3] = 1.0f;

    {
        float identity[16];
        raMat4Identity(identity);
        p->shadowViewProj.vptr = raHolderMat4();
        raMat4Assign(p->shadowViewProj.value, identity);
    }

    // The four array holders, each copy-constructed from an empty vector: they start empty. The
    // 64/16-byte strides are the `sar 6` / `sar 4` in sub_10046CC0 and sub_10046D60.
    p->shadowViewProjArray.vptr = raHolderMat4Array();    // off_101E1EA4, stride 64
    p->clampViewProjArray.vptr  = raHolderMat4Array();    // off_101E1EA4, stride 64
    p->shadowPosArray.vptr      = raHolderVec4Array();    // off_101E1EAC, stride 16
    p->shadowSizeArray.vptr     = raHolderVec4Array();    // off_101E1EAC, stride 16

    p->shadowCount.vptr  = raHolderInt();
    p->shadowCount.value = 0;

    p->tail10C       = 0;                                  // tail0FC starts empty

    raRegisterNames(g_raLightingOffsets, g_raLightingNames, kRaLightingNames, 11);

    // The last instruction of the shipped body.  Priority 3, the same one RaShaderConstants and
    // BufferManager register with.  The matching detach is the first thing sub_10044120 does, so a
    // stack-lifetime block leaves the list exactly as it found it.
    registerDeviceLostResetListener(static_cast<void*>(p), 3);
}

void raLightingParametersConstruct(void* storage)
{
    new (storage) RaLightingParameters();
}


// sub_10044120, PE 0x10044120.  An ordinary VC7.1 destructor: detach, free the owned buffers,
// republish each member's vptr on the way out, and release the two reference holders through their
// own vtable slot +0x08.
// The vectors' storage is released at the shipped points; their destructors then find them empty.
RaLightingParameters::~RaLightingParameters()
{
    RaLightingParameters* const p = this;

    p->vptr = raLightingParametersVtable();             // off_101E1EB4, republished first
    unregisterDeviceLostResetListener(static_cast<void*>(p));

    std::vector<unsigned char>().swap(p->tail0FC);

    p->shadowCount.vptr = raHolderInt();

    p->shadowSizeArray.vptr = raHolderVec4Array();
    std::vector<unsigned char>().swap(p->shadowSizeArray.value);

    p->shadowPosArray.vptr = raHolderVec4Array();
    std::vector<unsigned char>().swap(p->shadowPosArray.value);

    p->clampViewProjArray.vptr = raHolderMat4Array();
    std::vector<unsigned char>().swap(p->clampViewProjArray.value);

    p->shadowViewProjArray.vptr = raHolderMat4Array();
    std::vector<unsigned char>().swap(p->shadowViewProjArray.value);

    p->shadowViewProj.vptr    = raHolderMat4();
    p->overGrowthAmbient.vptr = raHolderVec4();
    p->matBones.vptr          = raHolderMatrixPointerArray();
    p->lightMapOffset.vptr    = raHolderVec4();

    // Restore the holder table before releasing its texture through IBase::release.
    {
        void* const held = p->lightMap.value;
        p->lightMap.vptr = raHolderTexture();
        if (held)
        {
            void** const vtbl = *reinterpret_cast<void***>(held);
            reinterpret_cast<int (__stdcall*)(void*)>(vtbl[2])(held);
        }
    }
    {
        void* const held = p->terrainLightMap.value;
        p->terrainLightMap.vptr = raHolderTexture();
        if (held)
        {
            void** const vtbl = *reinterpret_cast<void***>(held);
            reinterpret_cast<int (__stdcall*)(void*)>(vtbl[2])(held);
        }
    }

    p->unnamed008.vptr = raHolderVec4();
}

void raLightingParametersDestroy(void* storage)
{
    static_cast<RaLightingParameters*>(storage)->~RaLightingParameters();
}


// sub_100458E0, PE 0x100458E0.

RaObjectParameters::RaObjectParameters()
{
    RaObjectParameters* const p = this;
    void* const holder = raHolder();

    p->registry = &g_raObjectOffsets;        // &unk_1023E7D0
    p->vptr     = holder;

    {
        // The same identity matrix is rebuilt on the stack before every one of the six assigns,
        // which is what the shipped body does rather than building it once.
        float identity[16];

        raMat4Identity(identity);
        p->world.vptr = raHolderMat4();
        raMat4Assign(p->world.value, identity);

        raMat4Identity(identity);
        p->viewProjection.vptr = raHolderMat4();
        raMat4Assign(p->viewProjection.value, identity);

        raMat4Identity(identity);
        p->worldViewProjection.vptr = raHolderMat4();
        raMat4Assign(p->worldViewProjection.value, identity);

        raMat4Identity(identity);
        p->shadowProjMat.vptr = raHolderMat4();
        raMat4Assign(p->shadowProjMat.value, identity);

        raMat4Identity(identity);
        p->shadowOccProjMat.vptr = raHolderMat4();
        raMat4Assign(p->shadowOccProjMat.value, identity);

        raMat4Identity(identity);
        p->shadowTrapMat.vptr = raHolderMat4();
        raMat4Assign(p->shadowTrapMat.value, identity);
    }

    p->geomBones.vptr = raHolderMatrixPointerArray();
    p->geomBones.a    = 0;
    p->geomBones.b    = 0;

    p->transparency.vptr  = raHolderFloatSplat();
    p->transparency.value = 1.0f;

    p->objectSpaceCamPos.vptr = raHolderVec4();
    p->objectSpaceCamPos.value[0] = 1.0f; p->objectSpaceCamPos.value[1] = 1.0f;
    p->objectSpaceCamPos.value[2] = 1.0f; p->objectSpaceCamPos.value[3] = 1.0f;

    // Initialize the value before installing the holder table.
    p->windSpeed.value = 0.0f;
    p->windSpeed.vptr  = raHolderFloat();

    p->windDir.vptr = raHolderVec3();
    p->windDir.value[0] = 0.0f; p->windDir.value[1] = 0.0f; p->windDir.value[2] = 0.0f;

    p->userData.vptr = raHolderBytes();               // off_101E1E9C - a byte vector, empty

    p->heightOverTerrain.vptr  = raHolderFloat();
    p->heightOverTerrain.value = 0.0f;

    p->hemiMapSkyColor.vptr = raHolderVec4();
    p->hemiMapSkyColor.value[0] = 1.0f; p->hemiMapSkyColor.value[1] = 1.0f;
    p->hemiMapSkyColor.value[2] = 1.0f; p->hemiMapSkyColor.value[3] = 1.0f;

    p->objectSpaceWorldUp.vptr = raHolderVec3();
    p->objectSpaceWorldUp.value[0] = 0.0f;
    p->objectSpaceWorldUp.value[1] = 0.0f;
    p->objectSpaceWorldUp.value[2] = 0.0f;
    p->tail220 = 0;

    raRegisterNames(g_raObjectOffsets, g_raObjectNames, kRaObjectNames, 15);
}

void raObjectParametersConstruct(void* storage)
{
    new (storage) RaObjectParameters();
}


// sub_1004D900, PE 0x1004D900.  A pure teardown: republish thirteen member vptrs in reverse
// declaration order and free the one owned buffer.  It does NOT detach a device-lost listener,
// because sub_100458E0 never registers one.
RaObjectParameters::~RaObjectParameters()
{
    RaObjectParameters* const p = this;

    p->objectSpaceWorldUp.vptr = raHolderVec3();
    p->hemiMapSkyColor.vptr    = raHolderVec4();
    p->heightOverTerrain.vptr  = raHolderFloat();

    p->userData.vptr = raHolderBytes();
    std::vector<unsigned char>().swap(p->userData.value);   // freed here; its destructor finds it empty

    p->windDir.vptr           = raHolderVec3();
    p->windSpeed.vptr         = raHolderFloat();
    p->objectSpaceCamPos.vptr = raHolderVec4();
    p->transparency.vptr      = raHolderFloatSplat();
    p->geomBones.vptr         = raHolderMatrixPointerArray();

    p->shadowTrapMat.vptr       = raHolderMat4();
    p->shadowOccProjMat.vptr    = raHolderMat4();
    p->shadowProjMat.vptr       = raHolderMat4();
    p->worldViewProjection.vptr = raHolderMat4();
    p->viewProjection.vptr      = raHolderMat4();
    p->world.vptr               = raHolderMat4();
}

void raObjectParametersDestroy(void* storage)
{
    static_cast<RaObjectParameters*>(storage)->~RaObjectParameters();
}


// sub_10044F70, PE 0x10044F70.

void raLightArrayParametersConstruct(void* storage)
{
    RaLightArrayParameters* const p = static_cast<RaLightArrayParameters*>(storage);
    void* const holder = raHolder();

    p->registry = &g_raLightArrayOffsets;    // &unk_1023E770
    p->vptr     = holder;

    p->lights.vptr  = raHolderLightRecordPointer();
    p->lights.value = 0;

    p->lights1xVptr = raHolderLightRecordResolved();
    p->lights1xSelf = &p->lights;            // this + 8
    p->lights1xFn   = reinterpret_cast<void*>(&raLightArrayUpdate);

    raRegisterNames(g_raLightArrayOffsets, g_raLightArrayNames, kRaLightArrayNames, 2);
}

// The one-instruction inlined destructor: republish the +0x08 holder's vptr and nothing else.
void raLightArrayParametersDestroyInline(void* storage)
{
    static_cast<RaLightArrayParameters*>(storage)->lights.vptr = raHolderLightRecordPointer();
}

// PE 0x100450D0. Unreachable in 1.50: no code or data references. The block's copy constructor:
// the constructor's stores, then the source's light record assigned over this block's record
// (RaLightRecord's assignment, PE 0x100FF680), then the registry fill. Answers `storage`.
// shipped defect: the record pointer was stored as 0 two instructions earlier, so the assignment
// writes the 0x44-byte record through a null pointer.
void* raLightArrayParametersCopyConstruct(void* storage, const RaLightArrayParameters& other)
{
    RaLightArrayParameters* const p = static_cast<RaLightArrayParameters*>(storage);

    p->registry = &g_raLightArrayOffsets;    // &unk_1023E770
    p->vptr     = raHolder();

    p->lights.vptr  = raHolderLightRecordPointer();
    p->lights.value = 0;

    p->lights1xSelf = &p->lights;            // this + 8
    p->lights1xVptr = raHolderLightRecordResolved();
    p->lights1xFn   = reinterpret_cast<void*>(&raLightArrayUpdate);

    *static_cast<RaLightRecord*>(p->lights.value) =
        *static_cast<const RaLightRecord*>(other.lights.value);

    raRegisterNames(g_raLightArrayOffsets, g_raLightArrayNames, kRaLightArrayNames, 2);
    return storage;
}

// PE 0x10044100. Unreachable in 1.50: no code or data references. The block's assignment: unless
// both are the same block, the source's light record is assigned over this block's record
// (PE 0x100FF680); the holders and the record pointer stay. Answers `self`.
RaLightArrayParameters& raLightArrayParametersAssign(RaLightArrayParameters& self,
                                                     const RaLightArrayParameters& other)
{
    if (&self != &other)
        *static_cast<RaLightRecord*>(self.lights.value) =
            *static_cast<const RaLightRecord*>(other.lights.value);
    return self;
}


// sub_10046540, the 0x44 light record.  Fourteen zero stores
// (dwords 0..13), then 1.0f at dword 15 and dword 16.  Dword 14 (+0x38, the inverse squared
// range) is deliberately NOT written, exactly as shipped; the StaticMesh draw stores it per light.

RaLightRecord* raLightRecordConstruct(void* storage)
{
    RaLightRecord* const r = static_cast<RaLightRecord*>(storage);
    r->position[0] = 0.0f; r->position[1] = 0.0f; r->position[2] = 0.0f;
    r->direction[0] = 0.0f; r->direction[1] = 0.0f; r->direction[2] = 0.0f;
    r->color[0] = 0.0f; r->color[1] = 0.0f; r->color[2] = 0.0f;
    r->scaled24 = 0.0f;
    r->unread28[0] = 0.0f; r->unread28[1] = 0.0f; r->unread28[2] = 0.0f; r->unread28[3] = 0.0f;
    r->float3C = 1.0f;
    r->float40 = 1.0f;
    return r;
}

unsigned int raLightingParametersSize()   { return sizeof(RaLightingParameters); }
unsigned int raObjectParametersSize()     { return sizeof(RaObjectParameters); }
unsigned int raLightArrayParametersSize() { return sizeof(RaLightArrayParameters); }

