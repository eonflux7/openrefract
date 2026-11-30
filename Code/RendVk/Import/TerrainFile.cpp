// rend-rewrite M4.6: the retail import of terraindata.raw; see TerrainFile.h. Built into the renderer
// image, where the terrain types live.
#include "../../RendDX9Abi/PluginAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"
#include "../../RendDX9Abi/HostFileAbi.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../BF2/Core/StringUtil.h"
#include "../../BF2/Game/Main/IVideoOptions.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/Texture.h"

#include "TerrainFile.h"

#include <cstdarg>
#include <cstdio>
#include <new>
#include <string>

namespace rendvk {
namespace retail {

namespace {

namespace geom = ::dice::hfe::geom;
namespace dx9rend = ::dice::hfe::dx9rend;

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    std::fputs("[rend-vk] import: terrain file: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

bool fileExists(const std::string& path)
{
    return ::dice::hfe::fileManager->fileExists(::renddx9abi::makeHostString(path));
}

// A texture by name under mip class `mipClass`, as retail brackets its loads; under the current
// class when it is negative (the ring's maps).
void* textureNamed(const std::string& name, int mipClass)
{
    if (mipClass < 0)
        return dx9rend::textureManagerGetTexture(name);
    const int saved = dx9rend::textureManagerSwapDefaultMipClass(mipClass);
    void* const texture = dx9rend::textureManagerGetTexture(name);
    dx9rend::textureManagerSwapDefaultMipClass(saved);
    return texture;
}

void release(void*& texture)
{
    geom::terrainReleaseTexture(texture);
    texture = nullptr;
}

// The patch's maps' name suffix: its grid position from the corner patch (Terrain::load's "%02ix%02i").
std::string patchName(const geom::Terrain& t, const TerrainFilePatch& p)
{
    const int half = t.m_patchCount / 2;
    return ::dice::hfe::formatString("%02ix%02i", half + p.gridX, half + p.gridZ);
}

// The two detail maps, each only when a layer below the detail texture count reaches its three
// channels (QuadPatch::loadDetailMaps, mip class 6).
void loadDetailMaps(const geom::Terrain& t, TerrainFilePatch& p, int maxLayer)
{
    for (int k = 0; k < 2; ++k)
        if (!p.detailMap[k] && 3 * k <= maxLayer)
            p.detailMap[k] = textureNamed(t.m_detailmapBaseName + patchName(t, p) + "_" + std::to_string(k + 1), 6);
}

// The highest layer below the detail texture count the patch has, -1 if none.
int maxLayerOf(const geom::Terrain& t, const TerrainFilePatch& p)
{
    int max = -1;
    for (int i = 0; i < 32 && i < t.m_detailTextureCount; ++i)
        if (p.layers & (1u << i))
            max = i;
    return max;
}

// The detail texture records (Terrain::loadDetailTextures): each a name line, then its plane map,
// side tiling, top tiling, y offset and environment map. At low quality the fields are read and no
// record or texture is made.
void readDetailTextures(geom::Terrain& t, geom::TerrainRawReader& r)
{
    for (int n = 0; n < t.m_detailTextureCount; ++n)
    {
        geom::TerrainDetailTexture scratch;
        geom::TerrainDetailTexture* record = &scratch;
        if (!t.m_lowQuality)
        {
            record = new (::renddx9abi::engineAlloc(sizeof(geom::TerrainDetailTexture))) geom::TerrainDetailTexture();
            t.m_detailTextures.push_back(record);
        }
        std::string name;
        r.readLine(name, '\n');
        if (!t.m_lowQuality && !name.empty())
        {
            record->texture = textureNamed(name, 5);
            if (fileExists(name + "_normal"))
                record->normalTexture = textureNamed(name + "_normal", 5);
            if (fileExists(name + "_side"))
            {
                record->sideTexture = textureNamed(name + "_side", 5);
                if (fileExists(name + "_sideNormal"))
                    record->sideNormalTexture = textureNamed(name + "_sideNormal", 5);
            }
            else
            {
                // No side pair: the base pair serves for it, with a reference each.
                record->sideTexture = record->texture;
                record->sideNormalTexture = record->normalTexture;
                if (record->sideTexture)
                    dx9rend::textureAddRef(static_cast<dx9rend::EngineTexture*>(record->sideTexture));
                if (record->sideNormalTexture)
                    dx9rend::textureAddRef(static_cast<dx9rend::EngineTexture*>(record->sideNormalTexture));
            }
        }
        r.readByte(&record->planeMap);
        r.readVec2(&record->sideTiling);
        r.readU32(&record->topTiling);
        r.readU32(&record->yOffset);
        r.readByte(&record->envMap);
    }
}

void releaseDetailTextures(geom::Terrain& t)
{
    for (geom::TerrainDetailTexture* record : t.m_detailTextures)
        if (record)
        {
            record->~TerrainDetailTexture();
            ::renddx9abi::engineFree(record);
        }
    t.m_detailTextures.clear();
}

// The low-detail texture (Terrain::loadLowDetailTexture): lowdetailtexturelow.dds or
// lowdetailtexturehi.dds by the quality, else lowdetailtexture.dds, else the common default; mip
// class 3. Kept when the one wanted is already loaded.
void loadLowDetailTexture(geom::Terrain& t)
{
    std::string level;
    dx9rend::readStringSettingDefault("GLGameLevelPath", " FEEEEL ", level);
    const int mode = t.m_lowQuality ? 1 : 2;
    if (t.m_lowDetailTextureMode == mode)
        return;
    const std::string name = level + (t.m_lowQuality ? "lowdetailtexturelow.dds" : "lowdetailtexturehi.dds");
    if (fileExists(name))
    {
        // Retail stores the new texture over the old one without a release; this releases it.
        release(t.m_lowDetailTexture);
        t.m_lowDetailTexture = textureNamed(name, 3);
        t.m_lowDetailTextureMode = mode;
    }
    if (!t.m_lowDetailTexture && t.m_lowDetailTextureMode != 3)
    {
        const std::string fallback = level + "lowdetailtexture.dds";
        const bool plain = fileExists(fallback);
        t.m_lowDetailTexture = textureNamed(plain ? fallback : std::string("common/terrain/textures/Default.dds"), 3);
        t.m_lowDetailTextureMode = plain ? 3 : 4;
    }
}

// Skips the LOD tables and their index buffer (Terrain::loadLodTablesAndBaseGrid) and reads the
// compact flag.
void skipLodTables(geom::Terrain& t, geom::TerrainRawReader& r)
{
    // 0x1A on: 21 records of 2 + 18 + 18 words, then 64 of 6; before, three triples.
    const int words = t.m_rawVersion >= 0x1Au ? 21 * 38 + 64 * 6 : 9;
    r.seek(0, r.tell() + 4 * words);
    unsigned int indices = 0;
    r.readU32(&indices);
    r.seek(0, r.tell() + 2 * static_cast<int>(indices));
    if (t.m_rawVersion >= 0x19u)
        r.readByte(&t.m_compactVertices);
}

// One patch (QuadPatch::load and loadDetailLayers): its header, its vertices skipped, its detail
// layers' indices (each layer's tables and index list skipped), then its maps by name.
void readPatch(geom::Terrain& t, geom::TerrainRawReader& r, TerrainFilePatch& p)
{
    float sphere[4];
    r.readU32(&p.gridX);
    r.readU32(&p.gridZ);
    r.readU32(&p.maxHeight);
    r.readU32(&p.minHeight);
    r.read(sphere, sizeof(sphere));
    const int size = t.m_patchSize;
    p.worldX = static_cast<float>(static_cast<double>(p.gridX * size) * t.m_primaryWorldScale.x);
    p.worldZ = static_cast<float>(static_cast<double>(p.gridZ * size) * t.m_primaryWorldScale.z);
    r.seek(0, r.tell() + (t.m_compactVertices ? 20 : 24) * (size + 1) * (size + 1));

    int maxLayer = -1;
    int marker = 0;
    r.readU32(&marker);
    while (marker != -1)
    {
        // QuadPatchDetailLayer::load: the index, a vec3, three words, four bytes, the table count;
        // then the tables (three pairs of words each) and the indices.
        int index = 0;
        unsigned char skipped[12 + 4 + 4];
        unsigned int indexCount = 0, word = 0, tables = 0;
        r.readU32(&index);
        r.read(skipped, 12 + 4);
        r.readU32(&indexCount);
        r.readU32(&word);
        r.read(skipped, 4);
        r.readU32(&tables);
        r.seek(0, r.tell() + static_cast<int>(24 * tables + 2 * indexCount));
        if (index >= 0 && index < 32)
            p.layers |= 1u << index;
        if (index < t.m_detailTextureCount && index > maxLayer)
            maxLayer = index;
        r.readU32(&marker);
    }
    p.noDetail = maxLayer == -1;

    const std::string name = patchName(t, p);
    if (!p.noDetail)
    {
        p.colormap = textureNamed(t.m_colormapBaseName + name, 2);
        if (!t.m_lowQuality)
            loadDetailMaps(t, p, maxLayer);
        const std::string low = t.m_lowDetailmapBaseName + name;
        if (fileExists(low + ".dds"))
            p.lowDetailmap = textureNamed(low, 4);
    }
    p.lightmap = textureNamed(t.m_lightmapBaseName + name, 7);
}

// Grid vertices of retail's ring generator over [x0, x1] by [z0, z1] at `step`
// (Terrain::generateSurroundingGrid).
unsigned int gridVertices(int x0, int z0, int x1, int z1, int step)
{
    return static_cast<unsigned int>(((x1 - x0) / step + 1) * ((z1 - z0) / step + 1));
}

// The ring patch's placement (SurroundingPatch::setupPlacement): `h` is the primary's span in world
// units, `s` the secondary scale.
void ringPlacement(int slot, int h, float s, float m[16])
{
    for (int i = 0; i < 16; ++i)
        m[i] = 0.0f;
    m[10] = 1.0f;
    m[15] = 1.0f;
    const int left = -h - h / 2, right = h - h / 2, middle = -(h / 2);
    int x = 0, z = 0;
    switch (slot)
    {
    case 0: m[1] = s;  m[4] = -s; x = left + h;    z = right;     break;
    case 1: m[0] = s;  m[5] = s;  x = middle;      z = right;     break;
    case 2: m[0] = s;  m[5] = s;  x = right;       z = right;     break;
    case 3: m[1] = -s; m[4] = s;  x = right;       z = middle + h; break;
    case 4: m[1] = -s; m[4] = s;  x = right;       z = left + h;  break;
    case 5: m[0] = -s; m[5] = -s; x = middle + h;  z = left + h;  break;
    case 6: m[0] = -s; m[5] = -s; x = left + h;    z = left + h;  break;
    case 7: m[1] = s;  m[4] = -s; x = left + h;    z = middle;    break;
    }
    m[12] = static_cast<float>(x);
    m[13] = static_cast<float>(z);
}

// The surrounding ring (Terrain::loadSurroundingPatches, SurroundingPatch::load): slots until -1,
// each a header and its heights and normals, skipped, then its maps by name. False if the parse
// went wrong.
bool readRing(geom::Terrain& t, geom::TerrainRawReader& r, TerrainFile& f)
{
    // The ring's grids as buildSurroundingGeometry generates them: their vertex counts.
    const int span = static_cast<int>(static_cast<double>(t.m_heightmapSizeX - 1) * t.m_primaryWorldScale.x /
                                      t.m_secondaryWorldScale.x);
    const int q = span / 4, half = span / 2;
    const unsigned int side = gridVertices(0, 0, span, q, 1) + gridVertices(0, q, span, half, 2) +
                              gridVertices(0, half, span, span, 4);
    const unsigned int corner = gridVertices(0, 0, q, q, 1) + gridVertices(q, 0, half, q, 2) +
                                gridVertices(0, q, half, half, 2) + gridVertices(half, 0, span, half, 4) +
                                gridVertices(0, half, span, span, 4);
    const int h = static_cast<int>(t.m_primaryWorldScale.x) * (t.m_heightmapSizeX - 1);

    int slot = 0;
    r.readU32(&slot);
    while (slot != -1)
    {
        if (slot < 0 || slot > 7)
        {
            logf("surrounding slot %d: the file does not read as expected; the ring is left out", slot);
            return false;
        }
        TerrainFileRing& ring = f.ring[slot];
        ring.present = true;
        ring.corner = slot % 2 == 0;
        ringPlacement(slot, h, static_cast<float>(static_cast<int>(t.m_secondaryWorldScale.x)), ring.placement);
        unsigned char header[24];
        r.read(header, sizeof(header));  // max and min height, bounding sphere
        r.seek(0, r.tell() + 16 * static_cast<int>(ring.corner ? corner : side));
        const std::string suffix = "_s" + std::to_string(slot);
        ring.colormap = textureNamed(t.m_colormapBaseName + suffix, -1);
        ring.lowDetailmap = textureNamed(t.m_lowDetailmapBaseName + suffix, -1);
        r.readU32(&slot);
    }
    return true;
}

void releaseMaps(TerrainFile& f)
{
    for (TerrainFilePatch& p : f.patches)
    {
        release(p.colormap);
        release(p.detailMap[0]);
        release(p.detailMap[1]);
        release(p.lowDetailmap);
        release(p.lightmap);
    }
    for (TerrainFileRing& ring : f.ring)
    {
        release(ring.colormap);
        release(ring.lowDetailmap);
    }
}

} // namespace

bool loadTerrainFile(geom::Terrain& t, const std::string& path)
{
    releaseTerrainFile(t);
    if (dx9rend::rendererGetVideoOptions()->getQuality(0) == 1)
    {
        t.m_lowQuality = 1;
        t.m_lowQualityB = 1;
    }
    t.m_levelPath = path;

    geom::TerrainRawReader r;
    r.open(path, 2, 0, 0);
    if (!r.isOpen())
    {
        logf("%s does not open; the terrain has no patches", path.c_str());
        return false;
    }
    r.readU16(&t.m_rawVersion);
    r.readU16(&t.m_rawHasVersion);
    if (!t.m_rawHasVersion || t.m_rawVersion < 0x18u)
    {
        logf("%s is version %u (flag %u), before 0x18, which is not read; the terrain has no patches", path.c_str(),
             t.m_rawVersion, t.m_rawHasVersion);
        return false;
    }
    r.readVec3(&t.m_primaryWorldScale);
    r.readVec3(&t.m_secondaryWorldScale);
    r.readU32(&t.m_fileWord2C);
    r.readU32(&t.m_maxHeight);
    r.readU32(&t.m_minHeight);
    r.readU32(&t.m_patchSize);
    r.readByte(&t.m_subdividePatches);
    r.readU32(&t.m_patchCount);
    r.readU32(&t.m_patchDetailmapSize);
    r.readU32(&t.m_patchColormapSize);
    r.readLine(t.m_colormapBaseName, '\n');
    r.readLine(t.m_detailmapBaseName, '\n');
    r.readLine(t.m_lowDetailmapBaseName, '\n');
    r.readLine(t.m_lightmapBaseName, '\n');
    loadLowDetailTexture(t);
    r.readVec2(&t.m_farSideTiling);
    r.readU32(&t.m_farTopTilingHi);
    t.m_farTopTilingLow = t.m_farTopTilingHi;
    if (t.m_rawVersion >= 0x17u)
        r.readU32(&t.m_farTopTilingLow);
    r.readU32(&t.m_farYOffset);
    r.readVec3(&t.m_sunColor);
    t.m_sunColor.x *= 0.25f; t.m_sunColor.y *= 0.25f; t.m_sunColor.z *= 0.25f;
    r.readVec3(&t.m_giColor);
    t.m_giColor.x *= 0.5f; t.m_giColor.y *= 0.5f; t.m_giColor.z *= 0.5f;
    r.readVec3(&t.m_terrainWaterColor);
    r.readU32(&t.m_detailTextureCount);
    t.m_fileOffsetDetail = r.tell();
    readDetailTextures(t, r);
    skipLodTables(t, r);
    if (t.m_compactVertices)
    {
        logf("%s is compact terrain, which is not ported (decision 12 of M3); the terrain has no patches",
             path.c_str());
        return false;
    }

    TerrainFile* const f = new TerrainFile();
    t.m_vkFile = f;
    t.m_fileOffsetPatches = r.tell();
    const int count = t.m_patchCount > 0 ? t.m_patchCount * t.m_patchCount : 0;
    f->patches.resize(count);
    for (TerrainFilePatch& p : f->patches)
        readPatch(t, r, p);
    const bool ring = readRing(t, r, *f);
    r.close();

    int noDetail = 0, slots = 0;
    for (const TerrainFilePatch& p : f->patches)
        noDetail += p.noDetail;
    for (const TerrainFileRing& s : f->ring)
        slots += s.present;
    logf("version %u, %d by %d patches of %d, %zu detail textures%s, %d patches without layers, %d ring slots%s",
         t.m_rawVersion, t.m_patchCount, t.m_patchCount, t.m_patchSize, t.m_detailTextures.size(),
         t.m_lowQuality ? " (low quality: none loaded)" : "", noDetail, slots, ring ? "" : " (ring parse failed)");
    return true;
}

void reloadTerrainQuality(geom::Terrain& t)
{
    loadLowDetailTexture(t);
    TerrainFile* const f = t.m_vkFile;
    if (t.m_lowQuality)
    {
        releaseDetailTextures(t);
        if (f)
            for (TerrainFilePatch& p : f->patches)
            {
                release(p.detailMap[0]);
                release(p.detailMap[1]);
            }
        logf("low terrain quality: the detail textures and the patches' detail maps are released");
        return;
    }
    geom::TerrainRawReader r;
    r.open(t.m_levelPath, 2, 0, 0);
    if (!r.isOpen())
    {
        logf("%s does not open again; the detail textures are not loaded", t.m_levelPath.c_str());
        return;
    }
    r.seek(0, t.m_fileOffsetDetail);
    releaseDetailTextures(t);
    readDetailTextures(t, r);
    r.close();
    if (f)
        for (TerrainFilePatch& p : f->patches)
            if (!p.noDetail)
                loadDetailMaps(t, p, maxLayerOf(t, p));
    logf("high terrain quality: %zu detail textures and the patches' detail maps loaded", t.m_detailTextures.size());
}

void releaseTerrainFile(geom::Terrain& t)
{
    if (TerrainFile* const f = t.m_vkFile)
    {
        releaseMaps(*f);
        delete f;
        t.m_vkFile = nullptr;
    }
    releaseDetailTextures(t);
    release(t.m_lowDetailTexture);
    t.m_lowDetailTextureMode = 0;
}

} // namespace retail
} // namespace rendvk
