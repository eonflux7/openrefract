// The compiled road's bodies both flavours build: its IRoad and IGeometry tables, reference counting,
// bounds, chunk visibility, the queue insert and the transform. Included inside namespace geom by
// RoadCompiled.cpp and by the Vulkan flavour's road adapter (Code/RendVk/Adapter/Roads.cpp); not a
// translation unit of its own. The including file supplies RoadCompiled.h, RoadCompiledTemplate.h,
// QuadPatch.h, Terrain.h, Math/Frustum.h, RendDX9/RendDX9Math.h, Platform/X87Compat.h,
// RendMisc/IRenderView.h, RendDX9/RendDX9Base.h, the ABI headers, <cmath> and <cstdint>. The
// destructor, loadMesh and draw, which own the mesh's buffers, are each flavour's own.

namespace {

// dword_1021AE24 (820010, IRoad) and dword_1021AE58 (0x492FE0FE, IGeometry) - the two ids QI tests
// after IBase; both read as data.
const unsigned int kIID_IRoad     = 820010u;
const unsigned int kIID_IGeometry = 0x492FE0FEu;

// The 32-byte "RoadCompiled" vertex loadMesh writes: position (relative to the file's origin - the
// road compiler subtracts it), the two uv sets and the edge alpha.
struct RoadCompiledVertex
{
    float position[3];   // +0x00
    float uv0[2];        // +0x0C
    float uv1[2];        // +0x14
    float alpha;         // +0x1C
};

static_assert(sizeof(RoadCompiledVertex) == 32, "loadMesh creates the buffer with stride 0x20");

// Renderer +0x6A4, `drawRoads` - VideoOptions::apply's terrain-quality arm writes it (0 at quality 1,
// 1 at 2 and 3) and renderFrame's road block tests it. addToRenderQueue reads it through g_Renderer
// (`mov eax, g_Renderer; cmp byte ptr [eax+6A4h], 0`), unguarded. Read through BF2Render.cpp's
// render-switch accessor, keyed by that retail offset.
bool rendererDrawRoads()
{
    return dx9rend::rendererRenderSwitch(0x6A4) != 0;
}

RoadCompiled* fromGeometry(void* subobject)
{
    return reinterpret_cast<RoadCompiled*>(static_cast<unsigned char*>(subobject)
                                           - offsetof(RoadCompiled, m_geometry));   // retail +4
}


// THE IRoad table, seven slots. MSVC will not make a free function __thiscall; a
// __fastcall with an unused EDX is the same convention for these slots.

int RD9_THUNK rc_addRef(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiled*>(self)->addRef();
}

int RD9_THUNK rc_getRef(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiled*>(self)->getRef();
}

int RD9_THUNK rc_release(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiled*>(self)->release();
}

void* RD9_THUNK rc_queryInterface(void* self RD9_THUNK_EDX, unsigned int iid)
{
    return static_cast<RoadCompiled*>(self)->queryInterface(iid);
}

// +0x10, 0x1015AD30 - `ret`. [UNRESOLVED] role; nothing recovered calls it.
void RD9_THUNK rc_slot10(void* RD9_THUNK_EDX)
{
}

void RD9_THUNK rc_updateChunkVisibility(void* self RD9_THUNK_EDX, const Frustum* frustum)
{
    static_cast<RoadCompiled*>(self)->updateChunkVisibility(frustum);
}

bool RD9_THUNK rc_anyChunkVisible(void* self RD9_THUNK_EDX)
{
    return static_cast<RoadCompiled*>(self)->anyChunkVisible();
}

#if !defined(_MSC_VER)
// [CHOSEN, not recovered] Match the shared consumer interface under the native ABI.
void* const kRoadVtable[] =
{
    BF2_NATIVE_SLOT(::dice::hfe::geom::IRoad, addRef, rc_addRef),
    BF2_NATIVE_SLOT(::dice::hfe::geom::IRoad, getRef, rc_getRef),
    BF2_NATIVE_SLOT(::dice::hfe::geom::IRoad, release, rc_release),
    BF2_NATIVE_SLOT(::dice::hfe::geom::IRoad, queryInterface, rc_queryInterface),
    BF2_NATIVE_SLOT(::dice::hfe::geom::IRoad, draw, rc_slot10),
    BF2_NATIVE_SLOT(::dice::hfe::geom::IRoad, updateChunkVisibility, rc_updateChunkVisibility),
    BF2_NATIVE_SLOT(::dice::hfe::geom::IRoad, anyChunkVisible, rc_anyChunkVisible),
};
#else
void* const kRoadVtable[7] =
{
    reinterpret_cast<void*>(&rc_addRef),                  // +0x00  (shared with StaticMesh)
    reinterpret_cast<void*>(&rc_getRef),                  // +0x04  (shared with StaticMesh)
    reinterpret_cast<void*>(&rc_release),                 // +0x08
    reinterpret_cast<void*>(&rc_queryInterface),          // +0x0C
    reinterpret_cast<void*>(&rc_slot10),                  // +0x10  0x1015AD30  `ret`
    reinterpret_cast<void*>(&rc_updateChunkVisibility),   // +0x14
    reinterpret_cast<void*>(&rc_anyChunkVisible)          // +0x18
};
#endif


// THE IGeometry table, 0x1021E8E8 - 62 slots, `this` = the subobject at +4. The four IBase entries
// are MSVC adjustor thunks (`sub ecx, 4; jmp <primary body>`); every other entry that is not this
// class's own body is one of the image-wide default bodies, each read: its `retn N` fixes the arity.

int RD9_THUNK rg_addRef(void* self RD9_THUNK_EDX)
{
    return fromGeometry(self)->addRef();
}

int RD9_THUNK rg_getRef(void* self RD9_THUNK_EDX)
{
    return fromGeometry(self)->getRef();
}

int RD9_THUNK rg_release(void* self RD9_THUNK_EDX)
{
    return fromGeometry(self)->release();
}

void* RD9_THUNK rg_queryInterface(void* self RD9_THUNK_EDX, unsigned int iid)
{
    return fromGeometry(self)->queryInterface(iid);
}

void RD9_THUNK rg_emptyNoArgs(void* RD9_THUNK_EDX) { }                                  // 0x10037D40 `ret`
void RD9_THUNK rg_emptyOneArg(void* RD9_THUNK_EDX, int) { }                             // 0x100E13B0 `retn 4`
void RD9_THUNK rg_emptyTwoArgs(void* RD9_THUNK_EDX, int, int) { }                       // 0x100E1480 `retn 8`
void RD9_THUNK rg_emptyThreeArgs(void* RD9_THUNK_EDX, int, int, int) { }                // 0x10083AB0 `retn 0Ch`
void RD9_THUNK rg_emptySixArgs(void* RD9_THUNK_EDX, int, int, int, int, int, int) { }   // 0x10082D20 `retn 18h`
// The two zero bodies also fill pointer slots (+0x28 the light record, +0xA4 the root object, +0xCC the
// next geometry), so the zero is pointer-sized: the same `xor eax, eax` on x86, all of RAX on x64.
std::uintptr_t RD9_THUNK rg_returnsZero(void* RD9_THUNK_EDX) { return 0; }
std::uintptr_t RD9_THUNK rg_returnsZeroOneArg(void* RD9_THUNK_EDX, int) { return 0; }   // 0x10088060 `retn 4`
bool RD9_THUNK rg_returnsFalse(void* RD9_THUNK_EDX) { return false; }
bool RD9_THUNK rg_returnsFalseOneArg(void* RD9_THUNK_EDX, int) { return false; }        // 0x1005DA00 `retn 4`
int  RD9_THUNK rg_returnsOne(void* RD9_THUNK_EDX) { return 1; }
int  RD9_THUNK rg_returnsMinusOne(void* RD9_THUNK_EDX) { return -1; }
int  RD9_THUNK rg_returnsSeven(void* RD9_THUNK_EDX) { return 7; }
float RD9_THUNK rg_returnsMinusOneF(void* RD9_THUNK_EDX) { return -1.0f; }              // 0x10082D10 `fld -1.0`

// +0x18, (`retn 0Ch`) - the ObjectDrawer's deferred pass passes (renderView, occluder, 1);
// the body reads none of the three.
void RD9_THUNK rg_addToRenderQueue(void* self RD9_THUNK_EDX, void*, void*, int)
{
    fromGeometry(self)->addToRenderQueue();
}

// +0x34, 0x1015BB00 - `sub ecx, 4; jmp 0x1015BB60`, the scalar deleting destructor.
void* RD9_THUNK rg_destroy(void* self RD9_THUNK_EDX, unsigned int flags)
{
    return fromGeometry(self)->destroy(flags);
}

// +0x38, the same body as IRoad +0x04 (`mov eax, [ecx+34h]`), which on the subobject
// reads object +0x38: the template. ICF folded "getRef" and "getTemplate" into one function.
void* RD9_THUNK rg_getTemplate(void* self RD9_THUNK_EDX)
{
    return fromGeometry(self)->m_template;
}

// +0x40, 0x1015AD50 - `lea eax, [ecx+94h]`: the local bounds (object +0x98).
const void* RD9_THUNK rg_getLocalBounds(void* self RD9_THUNK_EDX)
{
    return &fromGeometry(self)->m_localBounds;
}

// +0x44, 0x1015AD60 - `fld dword ptr [ecx+54h]`: the file's radius (object +0x58).
float RD9_THUNK rg_getRadius(void* self RD9_THUNK_EDX)
{
    return fromGeometry(self)->m_radius;
}

// +0x48, 0x1015AD70 - `lea eax, [ecx+0D0h]`: the transform (object +0xD4).
const Mat4* RD9_THUNK rg_getTransform(void* self RD9_THUNK_EDX)
{
    return &fromGeometry(self)->m_transform;
}

// +0x50, (`retn 4`).
void RD9_THUNK rg_setTransform(void* self RD9_THUNK_EDX, const Mat4* transform)
{
    fromGeometry(self)->setTransform(transform);
}

// +0x68, 0x10082D30 - `add ecx, 4; jmp std::string::operator=`: the subobject's own name string
// (object +0x08). The shared body StaticMesh's +0x68 is; it answers the string.
std::string* RD9_THUNK rg_setName(void* self RD9_THUNK_EDX, const std::string& value)
{
    std::string& name = static_cast<GeometryInstanceData*>(self)->m_name;
    name = value;
    return &name;
}

#if !defined(_MSC_VER)
// [CHOSEN, not recovered] The opacity entry consumes a float on native targets;
// the shipped empty body discards the same four-byte carrier.
void rg_nativeOpacity(void* self, float opacity)
{
    unsigned int bits;
    std::memcpy(&bits, &opacity, sizeof(bits));
    rg_emptyOneArg(self, bits);
}
void* const kRoadGeometryVtable[] =
{
    reinterpret_cast<void*>(&rg_addRef),             // +0x00  0x1015BB30  thunk -> 0x10103C00
    reinterpret_cast<void*>(&rg_getRef),             // +0x04  0x1015BB40  thunk -> 0x10103C10
    reinterpret_cast<void*>(&rg_release),            // +0x08  0x1015BB50  thunk -> 0x1015BB10
    reinterpret_cast<void*>(&rg_queryInterface),     // +0x0C  0x1015BAF0  thunk -> 0x1015BAB0
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x10
    reinterpret_cast<void*>(&rg_returnsMinusOneF),   // +0x14  0x10082D10  -1.0f
    reinterpret_cast<void*>(&rg_addToRenderQueue),   // +0x18
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x1C
    reinterpret_cast<void*>(&rg_emptySixArgs),       // +0x20
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x24
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x28
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x2C
    reinterpret_cast<void*>(&rg_returnsFalseOneArg), // +0x30
    reinterpret_cast<void*>(&rg_destroy),            // +0x34  0x1015BB00  thunk -> 0x1015BB60
    reinterpret_cast<void*>(&rg_getTemplate),        // +0x38  (object +0x38)
    reinterpret_cast<void*>(&rg_returnsZeroOneArg),  // +0x3C
    reinterpret_cast<void*>(&rg_getLocalBounds),     // +0x40
    reinterpret_cast<void*>(&rg_getRadius),          // +0x44
    reinterpret_cast<void*>(&rg_getTransform),       // +0x48
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x4C
    reinterpret_cast<void*>(&rg_setTransform),       // +0x50
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x54
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x58
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x5C
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x60
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x64
    reinterpret_cast<void*>(&rg_setName),            // +0x68
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x6C
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x70
    reinterpret_cast<void*>(&rg_returnsOne),         // +0x74
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x78
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x7C
    reinterpret_cast<void*>(&rg_returnsOne),         // +0x80
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x84
    reinterpret_cast<void*>(&rg_returnsMinusOne),    // +0x88
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x8C
    reinterpret_cast<void*>(&rg_emptyThreeArgs),     // +0x90
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x94
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x98
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x9C  (setOwner: nothing kept)
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xA0
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xA4  (root object: null)
    reinterpret_cast<void*>(&rg_returnsFalse),       // +0xA8
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xAC
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xB0
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xB4
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xB8
    reinterpret_cast<void*>(&rg_returnsFalse),       // +0xBC
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0xC0
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xC4
    reinterpret_cast<void*>(&rg_returnsZeroOneArg),  // +0xC8
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xCC  (next geometry: none)
    reinterpret_cast<void*>(&rg_returnsFalse),       // +0xD0
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xD4
    reinterpret_cast<void*>(&rg_returnsFalse),       // +0xD8
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xDC
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xE0
    reinterpret_cast<void*>(&rg_returnsSeven),       // +0xE4
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xE8
    reinterpret_cast<void*>(&rg_returnsZeroOneArg),  // +0xEC
    reinterpret_cast<void*>(&rg_emptyNoArgs),        // +0xF0
    reinterpret_cast<void*>(&rg_nativeOpacity)       // +0xF4  (setOpacity: nothing kept)
};
#else
void* const kRoadGeometryVtable[62] =
{
    reinterpret_cast<void*>(&rg_addRef),             // +0x00  0x1015BB30  thunk -> 0x10103C00
    reinterpret_cast<void*>(&rg_getRef),             // +0x04  0x1015BB40  thunk -> 0x10103C10
    reinterpret_cast<void*>(&rg_release),            // +0x08  0x1015BB50  thunk -> 0x1015BB10
    reinterpret_cast<void*>(&rg_queryInterface),     // +0x0C  0x1015BAF0  thunk -> 0x1015BAB0
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x10
    reinterpret_cast<void*>(&rg_returnsMinusOneF),   // +0x14  0x10082D10  -1.0f
    reinterpret_cast<void*>(&rg_addToRenderQueue),   // +0x18
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x1C
    reinterpret_cast<void*>(&rg_emptySixArgs),       // +0x20
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x24
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x28
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x2C
    reinterpret_cast<void*>(&rg_returnsFalseOneArg), // +0x30
    reinterpret_cast<void*>(&rg_destroy),            // +0x34  0x1015BB00  thunk -> 0x1015BB60
    reinterpret_cast<void*>(&rg_getTemplate),        // +0x38  (object +0x38)
    reinterpret_cast<void*>(&rg_returnsZeroOneArg),  // +0x3C
    reinterpret_cast<void*>(&rg_getLocalBounds),     // +0x40
    reinterpret_cast<void*>(&rg_getRadius),          // +0x44
    reinterpret_cast<void*>(&rg_getTransform),       // +0x48
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x4C
    reinterpret_cast<void*>(&rg_setTransform),       // +0x50
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x54
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x58
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x5C
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x60
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x64
    reinterpret_cast<void*>(&rg_setName),            // +0x68
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x6C
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x70
    reinterpret_cast<void*>(&rg_returnsOne),         // +0x74
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x78
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x7C
    reinterpret_cast<void*>(&rg_returnsOne),         // +0x80
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x84
    reinterpret_cast<void*>(&rg_returnsMinusOne),    // +0x88
    reinterpret_cast<void*>(&rg_returnsZero),        // +0x8C
    reinterpret_cast<void*>(&rg_emptyThreeArgs),     // +0x90
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x94
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0x98
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0x9C  (setOwner: nothing kept)
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xA0
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xA4  (root object: null)
    reinterpret_cast<void*>(&rg_returnsFalse),       // +0xA8
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xAC
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xB0
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xB4
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xB8
    reinterpret_cast<void*>(&rg_returnsFalse),       // +0xBC
    reinterpret_cast<void*>(&rg_emptyTwoArgs),       // +0xC0
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xC4
    reinterpret_cast<void*>(&rg_returnsZeroOneArg),  // +0xC8
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xCC  (next geometry: none)
    reinterpret_cast<void*>(&rg_returnsFalse),       // +0xD0
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xD4
    reinterpret_cast<void*>(&rg_returnsFalse),       // +0xD8
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xDC
    reinterpret_cast<void*>(&rg_emptyOneArg),        // +0xE0
    reinterpret_cast<void*>(&rg_returnsSeven),       // +0xE4
    reinterpret_cast<void*>(&rg_returnsZero),        // +0xE8
    reinterpret_cast<void*>(&rg_returnsZeroOneArg),  // +0xEC
    reinterpret_cast<void*>(&rg_emptyNoArgs),        // +0xF0
    reinterpret_cast<void*>(&rg_emptyOneArg)         // +0xF4  (setOpacity: nothing kept)
};
#endif

// The two helpers setTransform and loadMesh share: the local bounds are the world bounds minus the
// transform's translation row (+0x104..+0x10C), with the dirty byte raised. Both shipped copies
// compute min.x, min.y, min.z, max.x, max.y, max.z in that order and store min.z first; only the
// finished values are observable.
void refreshLocalBounds(RoadCompiled& road)
{
    const float* const translation = &road.m_transform.m[12];
    const float minX = road.m_worldBounds.min.x - translation[0];
    const float minY = road.m_worldBounds.min.y - translation[1];
    const float minZ = road.m_worldBounds.min.z - translation[2];
    const float maxX = road.m_worldBounds.max.x - translation[0];
    const float maxY = road.m_worldBounds.max.y - translation[1];
    const float maxZ = road.m_worldBounds.max.z - translation[2];
    road.m_localBounds.min.z = minZ;
    road.m_localBounds.min.x = minX;
    road.m_localBounds.min.y = minY;
    road.m_localBounds.max.z = maxZ;
    road.m_localBounds.max.x = maxX;
    road.m_localBounds.max.y = maxY;
    road.m_localBounds.dirty = 1;
}

void clearBounds(MeshBounds& bounds)
{
    bounds.min.x = 0.0f; bounds.min.y = 0.0f; bounds.min.z = 0.0f;
    bounds.max.x = 0.0f; bounds.max.y = 0.0f; bounds.max.z = 0.0f;
    bounds.dirty = 1;
    bounds.originRadius = 0.0f;
    bounds.radius = 0.0f;
    bounds.extent.x = 0.0f; bounds.extent.y = 0.0f; bounds.extent.z = 0.0f;
    bounds.center.x = 0.0f; bounds.center.y = 0.0f; bounds.center.z = 0.0f;
}

void setIdentity(Mat4& matrix)
{
    for (int i = 0; i < 16; ++i)
        matrix.m[i] = 0.0f;
    matrix.m[0]  = 1.0f;
    matrix.m[5]  = 1.0f;
    matrix.m[10] = 1.0f;
    matrix.m[15] = 1.0f;
}

} // anonymous namespace


// Initializes geometry state and owned containers. loadMesh must run before drawing:
// index/chunk counts, visibility, version words, and allocator words remain uninitialized.
// PE 0x1015B1D0 (the shipped body writes the identity transform twice: the Mat4 member's
// construction, then the constructor body; one write is observable).
RoadCompiled::RoadCompiled(RoadCompiledTemplate* owner)
    : m_roadVptr(kRoadVtable)
    , m_geometry(kRoadGeometryVtable)
    , m_refCount(1)
    , m_template(owner)
    , m_vertexCount(0)
    , m_vertexBuffer(0)
    , m_indexBuffer(0)
    , m_radius(0.0f)
    , m_order(0)
{
    m_origin.x = 0.0f;
    m_origin.y = 0.0f;
    m_origin.z = 0.0f;
    clearBounds(m_worldBounds);
    clearBounds(m_localBounds);
    setIdentity(m_transform);
}

// IRoad.


// 0x10103C00 - `add [ecx+34h], 1; mov eax, [ecx+34h]`: it answers the new count.
int RoadCompiled::addRef()
{
    return ++m_refCount;
}

int RoadCompiled::getRef() const
{
    return m_refCount;
}

// at zero the object is destroyed through ITS OWN IGeometry table (`mov eax,[ecx+4];
// add ecx, 4; push 1; call [eax+34h]`), not by a direct call.
int RoadCompiled::release()
{
    const int remaining = --m_refCount;
    if (!remaining)
    {
        typedef void* (__thiscall* DestroyFn)(void*, unsigned int);
        reinterpret_cast<DestroyFn>(m_geometry.m_vptr[0x34 / 4])(&m_geometry, 1);
    }
    return remaining;
}

// PE 0x1015BAB0. IBase and IRoad (820010) answer with the object; IGeometry (0x492FE0FE) with the +4
// subobject. The shipped body tests `this` before adjusting - the static_cast's null guard, which a
// member function cannot observe.
void* RoadCompiled::queryInterface(unsigned int iid)
{
    if (iid == RD9_IID_IBASE || iid == kIID_IRoad)
        return this;
    if (iid == kIID_IGeometry)
        return &m_geometry;
    return 0;
}

// the scalar deleting destructor. It answers `this` (the object, not the subobject).
void* RoadCompiled::destroy(unsigned int flags)
{
    this->~RoadCompiled();
    if (flags & 1)
        ::renddx9abi::engineFree(this);
    return this;
}


// Updates 1.4+ chunk visibility by distance then frustum; older meshes are always visible.
// Requires terrain and compiled-road renderer singletons. Unordered distances are rejected.
// PE 0x1015AE70
void RoadCompiled::updateChunkVisibility(const Frustum* frustum)
{
#if defined(BF2_IMAGE_EDITOR) && BF2_IMAGE_EDITOR
    // [CHOSEN, not recovered] editor-only region (agents.md, Editor): over the editor's TerrainEditable,
    // which never builds a culler (Geom/TerrainEditable.cpp, region 2), no compiled road is visible - the walk
    // below reads the culler's view distance unguarded, as shipped. The retail editor drew road editables there,
    // not compiled roads.
    if (!terrain()->m_culler)
    {
        m_anyChunkVisible = 0;
        return;
    }
#endif
    if (m_versionMajor >= 1 && m_versionMinor >= 4)
    {
        const float maxDistance = static_cast<float>(terrain()->m_culler->param18)
                                * roadCompiledRendererViewDistanceScale();
        m_anyChunkVisible = 0;
        for (unsigned int i = 0; i < m_chunkCount; ++i)
        {
            const Vec3& centre = m_chunkCentres[i];
            const float dx = frustum->m_transformation.m[12] - centre.x;
            const float dy = frustum->m_transformation.m[13] - centre.y;
            const float dz = frustum->m_transformation.m[14] - centre.z;
            const float* const radius = &m_chunkRadii[i];
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
            // [CHOSEN, not recovered] the shipped body keeps the differences, squares, root and the
            // radius subtraction on the x87 stack and compares that against the stored float.
            using namespace bf2x87;
            const Real ex = sub(wide(frustum->m_transformation.m[12]), wide(centre.x));
            const Real ey = sub(wide(frustum->m_transformation.m[13]), wide(centre.y));
            const Real ez = sub(wide(frustum->m_transformation.m[14]), wide(centre.z));
            const Real root = squareRoot(add(add(mul(ez, ez), mul(ey, ey)), mul(ex, ex)));
            (void)dx; (void)dy; (void)dz;
            if (less(sub(root, wide(*radius)), wide(maxDistance)))
#else
            const float distance = std::sqrt((dz * dz + dy * dy) + dx * dx) - *radius;
            if (distance < maxDistance)
#endif
            {
                m_chunkVisible[i] = rendmath::frustumInside(*frustum, centre, *radius);
                m_anyChunkVisible |= m_chunkVisible[i] ? 1 : 0;
            }
            else
            {
                m_chunkVisible[i] = false;
            }
        }
    }
    else
    {
        m_anyChunkVisible = 1;
    }
}


// IGeometry +0x18, addToRenderQueue. Only while the renderer draws roads: the chunk pass
// against the renderer's view frustum (g_rendererBase vslot +0x48, then the view's +0x74) - a virtual
// call through this object's own IRoad table - and, when any chunk survived, the queue insert on the
// RoadCompiledRenderer singleton (unguarded).

void RoadCompiled::addToRenderQueue()
{
    if (!rendererDrawRoads())
        return;

    const Frustum* const frustum = dx9rend::rendererGetRenderView()->getFrustumPtr();
    typedef void (__thiscall* VisibilityFn)(void*, const Frustum*);
    reinterpret_cast<VisibilityFn>(m_roadVptr[0x14 / 4])(this, frustum);

    if (m_anyChunkVisible)
        roadCompiledRendererAdd(this);
}

// IGeometry +0x50, the transform copied in (sub_10030E80), then the local bounds
// re-derived from it.
// PE 0x1015ADD0
void RoadCompiled::setTransform(const Mat4* transform)
{
    m_transform = *transform;
    refreshLocalBounds(*this);
}
