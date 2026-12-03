// Terrain.cpp's bodies that other code shares: the origin scratch, the terraindata.raw reader, the
// detail texture record and the texture release. Included by Terrain.cpp in place, inside namespace
// geom; not a translation unit of its own. The Vulkan flavour, which replaces Terrain.cpp with its
// own terrain (Code/RendVk/Adapter/Terrain.cpp), includes it too (docs/subsystems/renderer/, M4.6).

namespace {

void releaseDetailTextureSlot(void*& slot)
{
    dx9rend::EngineTexture* const texture = static_cast<dx9rend::EngineTexture*>(slot);
    if (texture && !--texture->refCount)
    {
        dx9rend::textureDtor(texture);
        ::renddx9abi::engineFree(texture);
    }
    dx9rend::textureManagerEvictFromCache(slot);
}

// sub_100E11B0's guarded file static (dword_1025926C..74, guard bit 0 of dword_10259278).
unsigned int g_originScratchGuard = 0;
Vec3         g_originScratch;

} // anonymous namespace

// sub_100E11B0 - copies its argument into a file static and returns the static's address. The
// QuadPatch and SurroundingPatch loaders seed their centres through it.
const Vec3* terrainOriginScratch(const Vec3& in)
{
    if ((g_originScratchGuard & 1u) == 0)
    {
        g_originScratchGuard |= 1u;
        g_originScratch.x = 0.0f;
        g_originScratch.y = 0.0f;
        g_originScratch.z = 0.0f;
    }
    g_originScratch.x = in.x;
    g_originScratch.y = in.y;
    g_originScratch.z = in.z;
    return &g_originScratch;
}


// TerrainRawReader - the sub_10075DE0..sub_100763A0 family over the host stream.

// PE 0x100763A0 (the shipped body answers the reader pointer in eax; no caller reads it)
void TerrainRawReader::open(const std::string& path, int mode, int access, int /*unusedFourth*/)
{
    // sub_100763A0 (`retn 10h`). The fourth argument is popped and never read: FileManager +0x18
    // receives a literal 0 (0x100763A8) whatever the caller passed.
    m_stream = 0;
    ::renddx9abi::HostStream* const opened = ::dice::hfe::fileManager->open(
        ::renddx9abi::makeHostString(path),
        static_cast< ::renddx9abi::HostFileMode>(mode),
        static_cast< ::renddx9abi::HostFileAccess>(access), 0);
    if (m_stream)
    {
        m_stream->release();
        m_stream = 0;
    }
    m_stream = opened;
}

void TerrainRawReader::close()
{
    // sub_10075E00. Explicit close clears the slot after release; destruction only releases it.
    if (m_stream)
    {
        m_stream->release();
        m_stream = 0;
    }
}

unsigned int TerrainRawReader::read(void* dst, unsigned int n)
{
    return m_stream->read(dst, n);                                    // +0x10, unguarded as shipped
}

bool TerrainRawReader::readLine(std::string& out, char delimiter)
{
    // sub_10076000: one byte at a time into a 0x1000-byte stack buffer until the delimiter or a
    // short read; an empty line answers false without touching `out`.
    char buffer[0x1000];
    unsigned int n = 0;
    for (;;)
    {
        if (m_stream->read(buffer + n, 1) != 1)
            break;
        if (buffer[n] == delimiter)
            break;
        ++n;
    }
    buffer[n] = 0;
    if (n == 0)
        return false;
    out = buffer;
    return true;
}

// PE 0x10075E80 / ELF 0x84352F0: str() into a temporary, then stream +0x14 write(data, size); the
// count is the result. Unguarded as shipped. Unreachable in 1.50: no code or data references.
unsigned int TerrainRawReader::write(std::ostringstream& stream)
{
    const std::string text = stream.str();
    return m_stream->write(text.c_str(), static_cast<unsigned int>(text.size()));
}

int TerrainRawReader::tell()
{
    return static_cast< ::renddx9abi::HostNonlinearStream*>(m_stream)->getPosition();   // +0x34
}

void TerrainRawReader::seek(int origin, int offset)
{
    static_cast< ::renddx9abi::HostNonlinearStream*>(m_stream)->seek(
        static_cast< ::renddx9abi::HostSeekOrigin>(origin), offset);                     // +0x30
}


// TerrainDetailTexture - the 0x2C-byte record and its 23 table slots (Terrain.h has the table).

TerrainDetailTexture::TerrainDetailTexture()
{
    // (53 B), and the same stores inlined at the loader's two allocation sites
    // (0x100DD2A3.., 0x100DD38F..): four null textures, the two bytes, then 32.0f / 2.0f / 2.0f /
    // 0 / 0. +0x18 is 0x42000000 = 32.0f in all three initialisers
    // (0x100D8C61, 0x100DD2BE, 0x100DD39D); the tree stored 24.0f (0x41C00000). Every record the
    // loader builds has the word overwritten from the file before anything reads it, so a loaded
    // level never saw the difference; TerrainEditable's records (R1) keep the default.
    texture = 0;
    normalTexture = 0;
    sideTexture = 0;
    sideNormalTexture = 0;
    materialId = 0;
    planeMap = 0;
    topTiling = 32.0f;
    sideTiling.x = 2.0f;
    sideTiling.y = 2.0f;
    yOffset = 0.0f;                                                          // an integer 0 store
    envMap = 0;
}

// PE 0x100D8C80
TerrainDetailTexture::~TerrainDetailTexture()
{
    // Release each current handle, then reread its slot for cache eviction; slots stay unmodified.
    releaseDetailTextureSlot(texture);
    releaseDetailTextureSlot(normalTexture);
    releaseDetailTextureSlot(sideTexture);
    releaseDetailTextureSlot(sideNormalTexture);
}

// The 22 accessor slots, The five "TBM" bodies each build the debug-stream
// line sub_10074300(6, "...\geom\Terrain.h", line, "") << "TBM: ONLY FOR TERRAINEDITABLE!" and
// flush it (sub_10074690) before they build their answer - kept as one log line, as every recovered
// diagnostic in this image is. They are the shipped bodies of the plain record, not stubs of this
// tree: only the editable record (0x1021B780, package R1) stores the fields they refuse.
void TerrainDetailTexture::setName(std::string) {}                                      // +0x04 (`ret 1Ch`)

std::string TerrainDetailTexture::getName()                                             // +0x08 PE 0x100E1210
{
    ::renddx9abi::logf("[Terrain.h:144] TBM: ONLY FOR TERRAINEDITABLE!");
    return std::string("");
}

void TerrainDetailTexture::setColorTextureName(std::string) {}                          // +0x0C 0x100E1200 again

std::string TerrainDetailTexture::getColorTextureName()                                 // +0x10 PE 0x100E12A0
{
    ::renddx9abi::logf("[Terrain.h:147] TBM: ONLY FOR TERRAINEDITABLE!");
    return std::string("");
}

void TerrainDetailTexture::setEditableInt68(int) {}                                      // +0x14 0x100E13B0 nullsub (`ret 4`)

int TerrainDetailTexture::getEditableInt68()                                             // +0x18 PE 0x100E1330
{
    ::renddx9abi::logf("[Terrain.h:150] TBM: ONLY FOR TERRAINEDITABLE!");
    return 0;                                                                // `xor eax, eax`
}

// PE 0x100E1440
void TerrainDetailTexture::setMaterialId(unsigned char id) { materialId = id; }          // +0x1C
unsigned char TerrainDetailTexture::getMaterialId() { return materialId; }               // +0x20 (ICF)
// PE 0x100E1450
void TerrainDetailTexture::setPlaneMap(unsigned char value) { planeMap = value; }        // +0x24
unsigned char TerrainDetailTexture::getPlaneMap() { return planeMap; }                   // +0x28
// PE 0x100E1470
void TerrainDetailTexture::setTopTiling(float tiling) { topTiling = tiling; }            // +0x2C
float TerrainDetailTexture::getTopTiling() { return topTiling; }                         // +0x30 (ICF)
// PE 0x100E14B0
void TerrainDetailTexture::setSideTiling(Vec2 tiling) { sideTiling = tiling; }           // +0x34 (`ret 8`)
// PE 0x100E14D0
Vec2 TerrainDetailTexture::getSideTiling() { return sideTiling; }                        // +0x38 (hidden pointer)
// PE 0x101AFB50
void TerrainDetailTexture::setYOffset(float offset) { yOffset = offset; }                // +0x3C (ICF)
float TerrainDetailTexture::getYOffset() { return yOffset; }                             // +0x40 (ICF)

void TerrainDetailTexture::setColorTextureTiling(Vec2) {}                                // +0x44 0x100E1480 nullsub (`ret 8`)

Vec2 TerrainDetailTexture::getColorTextureTiling()                                       // +0x48 PE 0x100E14F0
{
    ::renddx9abi::logf("[Terrain.h:171] TBM: ONLY FOR TERRAINEDITABLE!");
    Vec2 zero;                                                               // both words stored 0
    zero.x = 0.0f;
    zero.y = 0.0f;
    return zero;
}

void TerrainDetailTexture::setLowDetailType(int) {}                                      // +0x4C 0x100E13B0 nullsub (`ret 4`)

int TerrainDetailTexture::getLowDetailType()                                             // +0x50 PE 0x100E13C0
{
    ::renddx9abi::logf("[Terrain.h:153] TBM: ONLY FOR TERRAINEDITABLE!");
    return 0;                                                                // `xor eax, eax`
}

// +0x54 / +0x58, the byte at +0x28, moved as it is (`mov [ecx+28h], al`
// / `mov al, [ecx+28h]`). The interface types are bool (the 2006 getLIInfo prints the getter through
// operator<<(bool)); the field stays the file's raw byte, so this getter differs from the shipped
// raw move only for a stored byte other than 0 or 1 (it answers 1). No 1.50 body calls slot +0x58:
// the draw and the TerrainEditable writer read the field.
// PE 0x100E1490
void TerrainDetailTexture::setEnvMap(bool value) { envMap = value; }
bool TerrainDetailTexture::getEnvMap() { return envMap != 0; }


void terrainReleaseTexture(void* texture)
{
    dx9rend::EngineTexture* const t = static_cast<dx9rend::EngineTexture*>(texture);
    if (t && !--t->refCount)
    {
        dx9rend::textureDtor(t);
        ::renddx9abi::engineFree(t);
    }
}
