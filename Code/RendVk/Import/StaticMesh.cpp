// rend-rewrite M3.5: the retail import of static meshes; see StaticMesh.h. Built into the renderer
// image, where the template types live.
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/StaticMeshTemplate.h"
#include "../../BF2/RendDX9/Texture.h"

#include "StaticMesh.h"
#include "StaticLayersBlock.h"
#include "Water.h"

#include "../D3D9Off/Bridge.h"
#include "../Lod/Lod.h"
#include "../Material/Foliage.h"
#include "../Material/Standard.h"
#include "../Scene/Scene.h"
#include "../Texture/Formats.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

namespace rendvk {
namespace retail {

namespace {

namespace geom = ::dice::hfe::geom;
namespace dx9rend = ::dice::hfe::dx9rend;

// The static-mesh combo flags (g_shaderComboFlags, StaticMeshTemplate.cpp's kStaticMeshShaderBitNames).
constexpr unsigned int kBase = 0x2u;
constexpr unsigned int kDetail = 0x4u;
constexpr unsigned int kDirt = 0x8u;
constexpr unsigned int kCrack = 0x10u;
constexpr unsigned int kParallaxDetail = 0x20u;
constexpr unsigned int kNormalBase = 0x40u;
constexpr unsigned int kNormalDetail = 0x80u;
constexpr unsigned int kNormalCrack = 0x100u;

// The ShaderMaterial's texture slots, fixed per layer by StaticMeshStateManager::createMaterial
// (staticMeshNextTextureSlot) and read so by staticMeshMaterialBindTextures.
enum Slot
{
    slotBase = 1,
    slotDetail = 2,
    slotDirt = 3,
    slotCrack = 4,
    slotNormal = 5,
    slotCrackNormal = 6,
};

// Roughness, specular occlusion and metalness by the material's texture paths and its gloss
// (decision 11 as amended). Retail's gloss is a smoothness mask: the detail map's alpha where the
// material has a detail map and no alpha test, else its StaticGloss (RaShaderSTM.fx,
// getCompositeDiffuse). A smooth surface is both glossier and less hidden by its small-scale
// geometry, so the gloss moves the roughness and the specular occlusion together, from each
// class's values at gloss 0 to those at gloss 1. Vanilla's static textures are mostly shared
// atlases, so the classes are coarse. The first pattern found in the base texture's path, else the
// detail texture's, else the template's, wins. Tuned by eye.
struct SurfaceClass
{
    const char* pattern;
    float roughness[2];  // at gloss 0 and 1
    float occlusion[2];  // the specular occlusion, likewise
    float metalness;
};
const SurfaceClass kClasses[] = {
    {"glass", {0.08f, 0.08f}, {1.0f, 1.0f}, 0.0f},      {"mirror", {0.08f, 0.08f}, {1.0f, 1.0f}, 0.0f},
    {"water", {0.08f, 0.08f}, {1.0f, 1.0f}, 0.0f},      {"tarmac", {0.9f, 0.65f}, {0.35f, 0.8f}, 0.0f},
    {"road", {0.9f, 0.65f}, {0.35f, 0.8f}, 0.0f},       {"rock", {0.9f, 0.65f}, {0.35f, 0.8f}, 0.0f},
    {"stone", {0.9f, 0.65f}, {0.35f, 0.8f}, 0.0f},      {"concrete", {0.9f, 0.6f}, {0.35f, 0.85f}, 0.0f},
    {"vegitation", {0.9f, 0.6f}, {0.35f, 0.8f}, 0.0f},  {"carrier", {0.8f, 0.4f}, {0.45f, 1.0f}, 0.0f},
    {"hull", {0.8f, 0.4f}, {0.45f, 1.0f}, 0.0f},        {"vehicles", {0.8f, 0.4f}, {0.45f, 1.0f}, 0.0f},
    {"wreck", {0.9f, 0.65f}, {0.3f, 0.7f}, 0.0f},       {"train", {0.85f, 0.45f}, {0.4f, 1.0f}, 0.0f},
};
const SurfaceClass kDefaultClass = {"", {0.9f, 0.5f}, {0.4f, 1.0f}, 0.0f};
// Leaves (foliageDesc): their wax reflects, but a crown hides most of it among its leaves.
constexpr float kLeafSpecularOcclusion = 0.4f;

std::string lower(const std::string& s)
{
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out;
}

const SurfaceClass& surfaceClass(const char* const paths[3])
{
    for (int p = 0; p < 3; ++p)
    {
        if (!paths[p] || !*paths[p])
            continue;
        const std::string path = lower(paths[p]);
        for (const SurfaceClass& c : kClasses)
            if (path.find(c.pattern) != std::string::npos)
                return c;
    }
    return kDefaultClass;
}

// The templates with imported instances, for refresh.
std::set<geom::StaticMeshTemplate*>& live()
{
    static std::set<geom::StaticMeshTemplate*> s;
    return s;
}

uint32_t g_imagesSeen = 0;  // texture::images() at the last refresh
uint32_t g_waterSeen = 0;   // waterGeneration() at the last refresh (M5.11)

// Whether the template's pool geometry has texture coordinate set `set`.
bool hasSet(const mesh::Geometry& g, int set)
{
    if (set < 0)
        return false;
    for (const mesh::Stream& s : g.streams)
        if (s.stride)
            for (uint8_t e = 0; e < s.elementCount; ++e)
                if (s.elements[e].usage == mesh::Usage::texcoord && s.elements[e].index == set)
                    return true;
    return false;
}

// A float as a 16-bit float, rounded to nearest; values past the range become infinity.
uint16_t toHalf(float f)
{
    uint32_t x;
    std::memcpy(&x, &f, sizeof(x));
    const uint32_t sign = (x >> 16) & 0x8000u;
    const int32_t exponent = int32_t((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t mantissa = x & 0x7FFFFFu;
    if (exponent <= 0)
    {
        if (exponent < -10)
            return uint16_t(sign);
        mantissa |= 0x800000u;
        const int shift = 14 - exponent;
        uint32_t h = mantissa >> shift;
        if ((mantissa >> (shift - 1)) & 1u)
            ++h;
        return uint16_t(sign | h);
    }
    if (exponent >= 31)
        return uint16_t(sign | 0x7C00u);
    uint32_t h = sign | (uint32_t(exponent) << 10) | (mantissa >> 13);
    if (mantissa & 0x1000u)
        ++h;
    return uint16_t(h);
}

const dx9rend::EngineTexture* slotTexture(const geom::ShaderMaterial* shader, int slot)
{
    return static_cast<const dx9rend::EngineTexture*>(shader->textures[slot]);
}

// The retail static layers model and its scene entry, registered on first use.
material::ModelId layersModel()
{
    static material::ModelId id = material::kNoModel;
    if (id == material::kNoModel)
    {
        material::ModelDesc desc;
        desc.name = "retail static layers";
        desc.blockBytes = sizeof(gpu::StaticLayers);
        id = material::registerModel(desc);
        if (id != material::kNoModel)
        {
            material::PassEntry entry;
            entry.pass = scene::kMaterialPass;
            entry.module = "staticlayersscene";
            material::addEntry(id, entry);
            entry.pass = scene::kCutoutDepthPass;
            entry.fragmentEntry = "psDepth";
            material::addEntry(id, entry);
            entry.pass = scene::kCutoutShadePass;
            entry.fragmentEntry = "psShade";
            material::addEntry(id, entry);
            gpuscene::addBlendedModel(id, "staticlayersblended");
        }
    }
    return id;
}

// A colour texture's sRGB view index; 0 (absent), logged, without one.
uint32_t colourIndex(gfx::Device& device, gfx::Texture texture, const std::string& name, const char* what)
{
    if (!texture)
        return 0;
    const uint32_t index = device.descriptor(texture, gfx::TextureView::srgb);
    if (!index)
    {
        static unsigned refused = 0;
        if (++refused <= 8)
            std::fprintf(stderr, "[rend-vk] import: %s's %s texture has no sRGB view; drawn without it%s\n",
                         name.c_str(), what, refused == 8 ? " (further ones are not logged)" : "");
        std::fflush(stderr);
    }
    return index;
}

// What a retail material holds, read once for either model.
struct Source
{
    // A layer's image; null while its texture has none yet (refresh brings it).
    gfx::Texture base, detail, dirt, crack, normal, crackNormal;
    // Whether the material has dirt or crack layers at all (flag, texture and coordinate set), which
    // picks the model whether or not their images are loaded yet.
    bool layered = false;
    int baseSet = 0, detailSet = -1, dirtSet = -1, crackSet = -1;
    bool normalOnDetail = false;
    bool cutout = false;
    const char* paths[3] = {nullptr, nullptr, nullptr};
    // Retail's gloss: the detail map's alpha (glossFromDetail), else the constant.
    bool glossFromDetail = false;
    float gloss = 0.1f;
};

float mix(const float v[2], float t)
{
    return v[0] + (v[1] - v[0]) * t;
}

Source readSource(const geom::StaticMeshTemplate& t, const geom::StaticMeshMaterial& m)
{
    Source s;
    const geom::ShaderMaterial* const shader = m.m_shaderMaterial;
    const unsigned int flags = shader->shaderCombo < 16 ? geom::g_shaderComboFlags[shader->shaderCombo] : 0u;
    const mesh::Geometry& g = t.m_gpuGeometry;
    // The extra sets in m_uvStreams[m_streamIndexA, B, C], which hold sets 1 to 5 (Mesh/Mesh.h). An
    // index the template's flags do not use is never written (finalizeMaterials), so it is read only
    // for a layer the flags name.
    const int detailSet = t.m_streamIndexA + 1;
    const int dirtSet = t.m_streamIndexB + 1;
    const int crackSet = t.m_streamIndexC + 1;
    auto named = [&](unsigned int need, int slot, int set) {
        return (flags & need) && slotTexture(shader, slot) && hasSet(g, set);
    };
    auto take = [&](unsigned int need, int slot, int set, gfx::Texture& out) {
        if (named(need, slot, set))
            out = texture::of(slotTexture(shader, slot));
    };
    const bool hasCrack = named(kCrack, slotCrack, crackSet);
    s.layered = named(kDirt, slotDirt, dirtSet) || hasCrack;
    take(kBase, slotBase, 0, s.base);
    take(kDetail | kParallaxDetail, slotDetail, detailSet, s.detail);
    take(kDirt, slotDirt, dirtSet, s.dirt);
    take(kCrack, slotCrack, crackSet, s.crack);
    // The normal map reads the base set (nbase) or the detail set (ndetail, parallax detail, which
    // is drawn as plain detail).
    s.normalOnDetail = (flags & (kNormalDetail | kParallaxDetail)) != 0;
    take(kNormalBase | kNormalDetail | kParallaxDetail, slotNormal, s.normalOnDetail ? detailSet : 0, s.normal);
    if (hasCrack)
        take(kNormalCrack, slotCrackNormal, crackSet, s.crackNormal);
    s.detailSet = named(kDetail | kParallaxDetail, slotDetail, detailSet) ? detailSet : -1;
    s.dirtSet = named(kDirt, slotDirt, dirtSet) ? dirtSet : -1;
    s.crackSet = hasCrack ? crackSet : -1;
    // Alpha modes 1 and 2 alpha-test (the AlphaTest parameter, staticMeshMaterialBindTextures).
    s.cutout = m.m_alphaMode == 1u || m.m_alphaMode == 2u;
    const dx9rend::EngineTexture* const base = slotTexture(shader, slotBase);
    const dx9rend::EngineTexture* const detail = slotTexture(shader, slotDetail);
    s.paths[0] = base ? base->name.c_str() : nullptr;
    s.paths[1] = detail ? detail->name.c_str() : nullptr;
    s.paths[2] = t.m_path.c_str();
    // The gloss: the detail map's alpha without an alpha test, else StaticGloss. A detail map whose
    // format has no alpha would give full gloss everywhere; it takes the constant instead.
    s.gloss = reinterpret_cast<const geom::RaMaterialParameters*>(m.m_parameters)->staticGloss.value;
    s.glossFromDetail = s.detailSet >= 0 && !s.cutout && detail && texture::hasAlpha(detail->format);
    return s;
}

material::standard::Desc standardDesc(const geom::StaticMeshTemplate& t, const Source& s)
{
    const SurfaceClass& c = surfaceClass(s.paths);
    material::standard::Desc d;
    d.name = t.m_name.c_str();
    d.baseColour = s.base;
    d.detailColour = s.detail;
    if (s.normalOnDetail)
        d.detailNormal = s.normal;
    else
        d.normal = s.normal;
    d.metalness = c.metalness;
    if (s.glossFromDetail)
    {
        d.mask = material::standard::Desc::Mask::detailAlpha;
        d.roughness[0] = c.roughness[0];
        d.roughness[1] = c.roughness[1];
        d.specularOcclusion[0] = c.occlusion[0];
        d.specularOcclusion[1] = c.occlusion[1];
    }
    else
    {
        d.roughness[0] = d.roughness[1] = mix(c.roughness, s.gloss);
        d.specularOcclusion[0] = d.specularOcclusion[1] = mix(c.occlusion, s.gloss);
    }
    d.texcoordSet = 0;
    d.detailTexcoordSet = static_cast<uint8_t>(s.detailSet > 0 ? s.detailSet : 0);
    d.state.alpha = s.cutout ? material::AlphaMode::cutout : material::AlphaMode::opaque;
    // A road's surface is drawn into the ground overlay (M5.7), blended by its base colour's alpha as
    // retail's road shader blends it, or whole for the "noBlend" ones.
    if (t.m_isRoad)
        d.state.alpha = t.m_roadNoBlend ? material::AlphaMode::opaque : material::AlphaMode::blended;
    return d;
}

gpu::StaticLayers layersBlock(const geom::StaticMeshTemplate& t, const Source& s)
{
    const SurfaceClass& c = surfaceClass(s.paths);
    gpu::StaticLayers b{};
    b.surface = {0.0f, c.metalness, 0.5f, 1.0f};
    if (s.glossFromDetail)
    {
        b.options.y = gpu::kStaticLayersMaskDetailAlpha;
        b.reflection = {c.roughness[0], c.roughness[1], c.occlusion[0], c.occlusion[1]};
    }
    else
    {
        const float r = mix(c.roughness, s.gloss), o = mix(c.occlusion, s.gloss);
        b.reflection = {r, r, o, o};
    }
    b.sets = {uint32_t(s.baseSet), uint32_t(s.detailSet > 0 ? s.detailSet : 0), uint32_t(s.dirtSet > 0 ? s.dirtSet : 0),
              uint32_t(s.crackSet > 0 ? s.crackSet : 0)};
    b.options.x = !s.normal ? gpu::kStaticLayersNormalNone
                  : s.normalOnDetail ? gpu::kStaticLayersNormalDetail
                                     : gpu::kStaticLayersNormalBase;
    b.maps.w = s.cutout ? material::gpu::kAlphaCutout : material::gpu::kAlphaOpaque;
    gfx::Device* const device = bridge::device();
    if (!device)
        return b;
    b.colours = {colourIndex(*device, s.base, t.m_name, "base"), colourIndex(*device, s.detail, t.m_name, "detail"),
                 colourIndex(*device, s.dirt, t.m_name, "dirt"), colourIndex(*device, s.crack, t.m_name, "crack")};
    b.maps.x = device->descriptor(s.normal);
    b.maps.y = device->descriptor(s.crackNormal);
    b.maps.z = device->sampler(material::standard::Desc::defaultSampler());
    return b;
}

bool usesLayers(const Source& s)
{
    return s.layered;
}

// Whether the material is a vegetation template's leaf material: retail draws the non-tiled
// materials of a tree's first geom with its leaf shader (StaticMeshDraw.inc, the vegetation arm), the
// rest (the "tile_" bark) as ordinary static meshes.
bool isLeaf(const geom::StaticMeshTemplate& t, const geom::StaticMeshMaterial& m)
{
    return t.m_isVegetation && m.m_vegetationNonTiled;
}

// A leaf material as a foliage surface (M5.5). Retail's leaf shader lights the card with the
// template's normals, which its vegetation pass points out from the leaves' centre unless the
// template keeps its own (ignoreLeafLighting): those are volume normals. Tuned by eye.
material::foliage::Desc foliageDesc(const geom::StaticMeshTemplate& t, const Source& s)
{
    material::foliage::Desc d;
    d.name = t.m_name.c_str();
    d.baseColour = s.base;
    d.texcoordSet = 0;
    d.roughness[0] = d.roughness[1] = 0.8f;
    d.specularOcclusion = kLeafSpecularOcclusion;
    d.transmissionColour[0] = 1.0f;
    d.transmissionColour[1] = 1.0f;
    d.transmissionColour[2] = 0.6f;
    d.transmissionStrength = 0.35f;
    d.volumeNormals = !t.m_keepVegetationNormals;
    d.state = material::foliage::Desc::defaultState();
    d.state.alpha = s.cutout ? material::AlphaMode::cutout : material::AlphaMode::opaque;
    // A road's surface is drawn into the ground overlay (M5.7), blended by its base colour's alpha as
    // retail's road shader blends it, or whole for the "noBlend" ones.
    if (t.m_isRoad)
        d.state.alpha = t.m_roadNoBlend ? material::AlphaMode::opaque : material::AlphaMode::blended;
    return d;
}

// Makes the part's instance, or rebuilds the block of the one it has. An instance of the other
// model is made again (it cannot happen while the template lives, since the model follows what the
// material names, but it costs nothing to keep right).
void translate(const geom::StaticMeshTemplate& t, StaticPart& part)
{
    const Source s = readSource(t, *part.material);
    const bool leaf = isLeaf(t, *part.material);
    const material::ModelId model = t.m_isWater ? water::model()
                                    : leaf      ? material::foliage::model()
                                    : usesLayers(s) ? layersModel() : material::standard::model();
    if (part.instance && material::model(part.instance) != model)
    {
        material::destroy(part.instance);
        part.instance = material::Instance();
    }
    if (t.m_isWater)
    {
        // A water surface (M5.11): retail's water texture and specular table are not read.
        const water::Desc d = waterSurface(t.m_import.waterSize, t.m_name.c_str());
        if (part.instance)
            water::update(part.instance, d);
        else
            part.instance = water::create(d);
        return;
    }
    if (model == layersModel())
    {
        const gpu::StaticLayers b = layersBlock(t, s);
        if (part.instance)
            material::update(part.instance, &b, sizeof(b));
        else
        {
            material::State state;
            state.alpha = s.cutout ? material::AlphaMode::cutout : material::AlphaMode::opaque;
            part.instance = material::create(model, state, &b, sizeof(b), t.m_name.c_str());
        }
        return;
    }
    if (leaf)
    {
        const material::foliage::Desc d = foliageDesc(t, s);
        if (part.instance)
            material::foliage::update(part.instance, d);
        else
            part.instance = material::foliage::create(d);
        return;
    }
    const material::standard::Desc d = standardDesc(t, s);
    if (part.instance)
        material::standard::update(part.instance, d);
    else
        part.instance = material::standard::create(d);
}

// Counts for the load log.
struct Totals
{
    uint32_t standard = 0;
    uint32_t layers = 0;
    uint32_t foliage = 0;
    uint32_t failed = 0;
    uint32_t water = 0;  // M5.11, logged for water templates only
};
Totals g_totals;

StaticPart* findPart(StaticTemplate& imported, const geom::StaticMeshMaterial& m)
{
    const auto it = std::lower_bound(imported.parts.begin(), imported.parts.end(), &m,
                                     [](const StaticPart& p, const geom::StaticMeshMaterial* key) { return p.material < key; });
    return it == imported.parts.end() || it->material != &m ? nullptr : &*it;
}

// Registers the template as a scene mesh: its parts in the order of its material tree (geom, lod,
// material), each lod's materials one variant with the lod's bounds. A geom with generated levels
// gets one more variant, its lod 0 with them, after its lods; each level's parts follow it.
void registerMesh(geom::StaticMeshTemplate& t)
{
    StaticTemplate& imported = t.m_import;
    gpuscene::removeMesh(imported.mesh);
    imported.mesh = gpuscene::MeshId();
    imported.firstVariant.clear();
    imported.generatedVariant.clear();
    std::vector<gpuscene::Part> parts;
    std::vector<gpuscene::Variant> variants;
    std::vector<gpuscene::Level> levels;
    for (size_t g = 0; g < t.m_materials.size(); ++g)
    {
        imported.firstVariant.push_back(static_cast<uint32_t>(variants.size()));
        imported.generatedVariant.push_back(~0u);
        for (size_t l = 0; l < t.m_materials[g].size(); ++l)
        {
            gpuscene::Variant v;
            v.firstPart = static_cast<uint32_t>(parts.size());
            for (const geom::StaticMeshMaterial& m : t.m_materials[g][l])
            {
                StaticPart* const it = findPart(imported, m);
                if (!it)
                    continue;
                it->scenePart = static_cast<uint32_t>(parts.size());
                gpuscene::Part part;
                part.firstIndex = it->firstIndex;
                part.indexCount = it->indexCount;
                part.vertexOffset = it->vertexOffset;
                part.material = it->instance;
                parts.push_back(part);
            }
            v.partCount = static_cast<uint32_t>(parts.size()) - v.firstPart;
            if (g < t.m_geoms.size() && l < t.m_geoms[g].lods.size())
            {
                // Grown by how far the wind moves a vertex (M5.5).
                const geom::MeshBounds& b = t.m_geoms[g].lods[l].bounds;
                const float reach = imported.windReach;
                v.boundsMin[0] = b.min.x - reach;
                v.boundsMin[1] = b.min.y - reach;
                v.boundsMin[2] = b.min.z - reach;
                v.boundsMax[0] = b.max.x + reach;
                v.boundsMax[1] = b.max.y + reach;
                v.boundsMax[2] = b.max.z + reach;
            }
            variants.push_back(v);
        }

        const size_t levelCount = g < imported.levelErrors.size() ? imported.levelErrors[g].size() : 0;
        if (!levelCount || t.m_materials[g].empty())
            continue;
        gpuscene::Variant generated = variants[imported.firstVariant[g]];
        generated.firstLevel = static_cast<uint32_t>(levels.size());
        generated.levelCount = static_cast<uint32_t>(levelCount);
        for (size_t k = 0; k < levelCount; ++k)
        {
            gpuscene::Level level;
            level.firstPart = static_cast<uint32_t>(parts.size());
            level.error = imported.levelErrors[g][k];
            for (const geom::StaticMeshMaterial& m : t.m_materials[g][0])
            {
                StaticPart* const it = findPart(imported, m);
                if (!it || k >= it->levels.size())
                    continue;
                it->levels[k].scenePart = static_cast<uint32_t>(parts.size());
                gpuscene::Part part;
                part.firstIndex = it->levels[k].firstIndex;
                part.indexCount = it->levels[k].indexCount;
                part.vertexOffset = it->vertexOffset;
                part.material = it->instance;
                parts.push_back(part);
            }
            level.partCount = static_cast<uint32_t>(parts.size()) - level.firstPart;
            levels.push_back(level);
        }
        imported.generatedVariant[g] = static_cast<uint32_t>(variants.size());
        variants.push_back(generated);
    }
    if (parts.empty())
        return;
    gpuscene::MeshDesc desc;
    desc.geometry = &t.m_gpuGeometry;
    desc.parts = parts.data();
    desc.partCount = static_cast<uint32_t>(parts.size());
    desc.variants = variants.data();
    desc.variantCount = static_cast<uint32_t>(variants.size());
    desc.levels = levels.empty() ? nullptr : levels.data();
    desc.levelCount = static_cast<uint32_t>(levels.size());
    desc.name = t.m_name.c_str();
    imported.mesh = gpuscene::addMesh(desc);
}

// Generates each geom's levels from its lod 0 (Lod/Lod.h), with the parts still in the order of the
// material tree, and frees the positions. `indices` (`count` of them) are the lists the parts
// address; when levels are made, `lists` becomes those lists followed by the levels.
void generateLevels(geom::StaticMeshTemplate& t, const uint16_t* indices, uint32_t count, std::vector<uint16_t>& lists)
{
    StaticTemplate& imported = t.m_import;
    imported.levelErrors.assign(t.m_materials.size(), std::vector<float>());
    if (imported.positions.size() < 3ull * t.m_vertexCount || t.m_vertexCount == 0)
    {
        std::vector<float>().swap(imported.positions);
        return;
    }
    std::vector<uint16_t> generated;
    size_t first = 0;  // the geom's first part in the tree's order
    for (size_t g = 0; g < t.m_materials.size(); ++g)
    {
        size_t lod0 = 0, all = 0;
        for (size_t l = 0; l < t.m_materials[g].size(); ++l)
        {
            all += t.m_materials[g][l].size();
            if (l == 0)
                lod0 = t.m_materials[g][l].size();
        }
        std::vector<lod::Range> ranges;
        for (size_t p = first; p < first + lod0 && p < imported.parts.size(); ++p)
        {
            lod::Range r;
            r.firstIndex = imported.parts[p].firstIndex;
            r.indexCount = imported.parts[p].indexCount;
            r.vertexOffset = imported.parts[p].vertexOffset;
            ranges.push_back(r);
        }
        if (!ranges.empty())
        {
            lod::Input in;
            in.positions = imported.positions.data();
            in.vertexCount = t.m_vertexCount;
            in.indices = indices;
            in.ranges = ranges.data();
            in.rangeCount = static_cast<uint32_t>(ranges.size());
            in.name = t.m_name.c_str();
            const std::vector<lod::Level> levels = lod::generate(in, generated);
            for (const lod::Level& level : levels)
            {
                imported.levelErrors[g].push_back(level.error);
                for (size_t r = 0; r < level.ranges.size(); ++r)
                {
                    StaticPart::Level pl;
                    pl.firstIndex = count + level.ranges[r].firstIndex;
                    pl.indexCount = level.ranges[r].indexCount;
                    imported.parts[first + r].levels.push_back(pl);
                }
            }
        }
        first += all;
    }
    std::vector<float>().swap(imported.positions);
    if (generated.empty())
        return;
    if (lists.empty())
        lists.assign(indices, indices + count);
    lists.insert(lists.end(), generated.begin(), generated.end());

    // The load log's line for the levels, every 64 templates.
    static uint32_t templates = 0;
    if (++templates % 64 == 1)
    {
        const lod::Totals totals = lod::totals();
        std::fprintf(stderr,
                     "[rend-vk] lod: %u meshes, %u levels, %.1f ms; level indices %.2f times the full detail's\n",
                     totals.meshes, totals.levels, totals.milliseconds,
                     totals.inputIndices ? double(totals.levelIndices) / double(totals.inputIndices) : 0.0);
        std::fflush(stderr);
    }
}

} // namespace

namespace {

// The square root of the area seen from above of a template's geom 0, lod 0 (its first parts, in
// the material tree's order), from the file's positions (M5.11).
float waterArea(const geom::StaticMeshTemplate& t, const uint16_t* indices, size_t count)
{
    const StaticTemplate& imported = t.m_import;
    if (t.m_materials.empty() || t.m_materials[0].empty() || imported.positions.empty())
        return 0.0f;
    const size_t vertices = imported.positions.size() / 3;
    double area = 0.0;
    const size_t parts = std::min(t.m_materials[0][0].size(), imported.parts.size());
    for (size_t p = 0; p < parts; ++p)
    {
        const StaticPart& part = imported.parts[p];
        for (uint32_t i = 0; i + 2 < part.indexCount && part.firstIndex + i + 2 < count; i += 3)
        {
            size_t v[3];
            for (int k = 0; k < 3; ++k)
                v[k] = size_t(int64_t(indices[part.firstIndex + i + k]) + part.vertexOffset);
            if (v[0] >= vertices || v[1] >= vertices || v[2] >= vertices)
                continue;
            const float* a = &imported.positions[v[0] * 3];
            const float* b = &imported.positions[v[1] * 3];
            const float* c = &imported.positions[v[2] * 3];
            area += 0.5 * std::fabs(double(b[0] - a[0]) * (c[2] - a[2]) - double(b[2] - a[2]) * (c[0] - a[0]));
        }
    }
    return static_cast<float>(std::sqrt(area));
}

} // namespace

void staticIndices(geom::StaticMeshTemplate& t, const uint16_t* indices, uint32_t count, std::vector<uint16_t>& lists)
{
    StaticTemplate& imported = t.m_import;
    imported.parts.clear();
    lists.clear();
    const bool strips = t.m_primitiveType == 5u;
    for (const geom::StaticMeshLodMaterialLists& lods : t.m_materials)
        for (const geom::StaticMeshMaterialList& materials : lods)
            for (const geom::StaticMeshMaterial& m : materials)
            {
                StaticPart part;
                part.material = &m;
                part.vertexOffset = static_cast<int32_t>(m.m_vertexStart);
                if (!strips)
                {
                    // MeshTemplate's lists: three indices per primitive.
                    part.firstIndex = m.m_indexStart;
                    part.indexCount = m.m_primitiveCount * 3u;
                }
                else
                {
                    // A strip of m_primitiveCount triangles from m_indexStart: every other triangle's
                    // winding flips, and triangles with a repeated index join strips.
                    part.firstIndex = static_cast<uint32_t>(lists.size());
                    for (uint32_t i = 0; i < m.m_primitiveCount && m.m_indexStart + i + 2 < count; ++i)
                    {
                        const uint16_t* const v = indices + m.m_indexStart + i;
                        if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2])
                            continue;
                        lists.push_back(v[i & 1u ? 1 : 0]);
                        lists.push_back(v[i & 1u ? 0 : 1]);
                        lists.push_back(v[2]);
                    }
                    part.indexCount = static_cast<uint32_t>(lists.size()) - part.firstIndex;
                }
                if (part.firstIndex + part.indexCount > (strips ? lists.size() : count))
                    part.indexCount = 0;  // a range past the indices is not drawn
                imported.parts.push_back(part);
            }
    if (t.m_isWater)
        imported.waterSize = waterArea(t, strips ? lists.data() : indices, strips ? lists.size() : count);
    generateLevels(t, strips ? lists.data() : indices, strips ? static_cast<uint32_t>(lists.size()) : count, lists);
    std::sort(imported.parts.begin(), imported.parts.end(),
              [](const StaticPart& a, const StaticPart& b) { return a.material < b.material; });
    if (strips)
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            std::fprintf(stderr, "[rend-vk] import: %s: triangle strips rewritten as lists (logged once)\n",
                         t.m_name.c_str());
            std::fflush(stderr);
        }
    }
}

void staticWind(geom::StaticMeshTemplate& t, void* out)
{
    // The bend grows with the square of the height, as retail's sway does; at strength 1 a vertex
    // 15 m up leans about 0.45 m before the gusts and the sway. Leaves flutter by up to 4 cm, less
    // in the lowest 3 m. Tuned by eye with the wind's defaults (Wind/Wind.h).
    constexpr float kBendPerSquareMetre = 1.0f / 512.0f;
    constexpr float kFlutter = 0.04f;
    constexpr float kFlutterRamp = 3.0f;

    std::vector<uint8_t> leaf(t.m_vertexCount, 0);
    if (!t.m_materials.empty())
        for (const geom::StaticMeshMaterialList& materials : t.m_materials[0])
            for (const geom::StaticMeshMaterial& m : materials)
                if (m.m_vegetationNonTiled)
                    for (uint32_t v = m.m_vertexStart; v < m.m_vertexStart + m.m_vertexCount && v < t.m_vertexCount; ++v)
                        leaf[v] = 1;

    uint16_t* const halves = static_cast<uint16_t*>(out);
    float bendMax = 0.0f, flutterMax = 0.0f;
    for (uint32_t v = 0; v < t.m_vertexCount; ++v)
    {
        const float* const p = reinterpret_cast<const float*>(static_cast<const char*>(t.m_vertexData) +
                                                              size_t(t.m_vertexStride) * v);
        const float y = std::max(p[1], 0.0f);
        const float bend = y * y * kBendPerSquareMetre;
        const float flutter = leaf[v] ? kFlutter * std::min(y / kFlutterRamp, 1.0f) : 0.0f;
        bendMax = std::max(bendMax, bend);
        flutterMax = std::max(flutterMax, flutter);
        halves[4 * v + 0] = toHalf(bend);
        halves[4 * v + 1] = toHalf(flutter);
        halves[4 * v + 2] = toHalf(1.0f);
        halves[4 * v + 3] = toHalf(0.0f);
    }
    // The gusts and the sway move a vertex by up to about twice its bend (Shaders/wind.slang).
    t.m_import.windReach = 2.0f * bendMax + flutterMax;
}

// A road template at most this tall (its lod 0's bounds) is flat: painted into the ground overlay.
constexpr float kFlatRoadHeight = 0.1f;

// An attribute of the template's pool geometry for the overlay: the element of `usage` and `index` in
// whichever stream holds it; absent when none does.
overlay::Attribute geometryAttribute(const mesh::Geometry& g, mesh::Usage usage, int index)
{
    overlay::Attribute a;
    for (const mesh::Stream& st : g.streams)
        if (st.stride)
            for (uint8_t e = 0; e < st.elementCount; ++e)
                if (st.elements[e].usage == usage && st.elements[e].index == index)
                {
                    a.offset = st.offset + st.elements[e].offset;
                    a.stride = st.stride;
                    a.type = st.elements[e].type;
                    return a;
                }
    return a;
}

// A road template's overlay mesh (M5.7): geom 0, lod 0, each part with its standard surface and the
// lod's bounds. The overlay's second set is the detail set the parts read (the write pass reads any
// set but 0 from it).
void buildRoadMesh(geom::StaticMeshTemplate& t)
{
    StaticTemplate& imported = t.m_import;
    overlay::removeMesh(imported.roadMesh);
    imported.roadMesh = overlay::MeshId();
    if (t.m_materials.empty() || t.m_materials[0].empty() || t.m_geoms.empty() || t.m_geoms[0].lods.empty())
        return;
    // Only a flat road template paints the ground (the intersections and the concrete slabs); a
    // taller one stays a mesh of the scene, drawn where it stands.
    const geom::MeshBounds& bounds = t.m_geoms[0].lods[0].bounds;
    const float height = bounds.max.y - bounds.min.y;
    if (height > kFlatRoadHeight)
    {
        ::renddx9abi::logf("StaticMesh import: road %s is %.2f m tall: drawn as a mesh, not in the ground overlay",
                           t.m_name.c_str(), height);
        return;
    }
    const mesh::Geometry& g = t.m_gpuGeometry;
    std::vector<overlay::Piece> pieces;
    int detailSet = -1;
    for (const geom::StaticMeshMaterial& m : t.m_materials[0][0])
    {
        StaticPart* const part = findPart(imported, m);
        if (!part || !part->instance)
            continue;
        if (detailSet < 0)
        {
            const int set = readSource(t, m).detailSet;
            if (set > 0)
                detailSet = set;
        }
        overlay::Piece piece;
        piece.firstIndex = part->firstIndex;
        piece.indexCount = part->indexCount;
        piece.vertexOffset = part->vertexOffset;
        piece.material = part->instance;
        piece.boundsMin[0] = bounds.min.x;
        piece.boundsMin[1] = bounds.min.y;
        piece.boundsMin[2] = bounds.min.z;
        piece.boundsMax[0] = bounds.max.x;
        piece.boundsMax[1] = bounds.max.y;
        piece.boundsMax[2] = bounds.max.z;
        pieces.push_back(piece);
    }
    if (pieces.empty())
        return;
    overlay::MeshDesc md;
    md.vertices = g.vertices;
    md.indices = g.indices;
    md.position = geometryAttribute(g, mesh::Usage::position, 0);
    md.texcoord[0] = geometryAttribute(g, mesh::Usage::texcoord, 0);
    md.texcoord[1] = geometryAttribute(g, mesh::Usage::texcoord, detailSet > 0 ? detailSet : 0);
    std::memcpy(md.positionScale, g.positionScale, sizeof(md.positionScale));
    md.texcoordScale = g.texcoordScale;
    md.pieces = pieces.data();
    md.pieceCount = static_cast<uint32_t>(pieces.size());
    md.name = t.m_name.c_str();
    imported.roadMesh = overlay::addMesh(md);
    ::renddx9abi::logf("StaticMesh import: road %s is %.2f m tall: %u parts in the ground overlay", t.m_name.c_str(),
                       height, static_cast<unsigned>(pieces.size()));
}

void staticMaterials(geom::StaticMeshTemplate& t)
{
    StaticTemplate& imported = t.m_import;
    if (imported.parts.empty())
        return;
    uint32_t standard = 0, layers = 0, foliage = 0, failed = 0;
    for (StaticPart& part : imported.parts)
    {
        translate(t, part);
        if (!part.instance)
            ++failed;
        else if (material::model(part.instance) == water::model())
            ++g_totals.water;
        else if (material::model(part.instance) == material::foliage::model())
            ++foliage;
        else if (material::model(part.instance) == layersModel())
            ++layers;
        else
            ++standard;
    }
    live().insert(&t);
    registerMesh(t);
    if (t.m_isRoad)
        buildRoadMesh(t);
    if (t.m_isWater)
        ::renddx9abi::logf("StaticMesh import: water %s is %.1f m across: %u water surfaces (total %u)", t.m_name.c_str(),
                           imported.waterSize, static_cast<unsigned>(imported.parts.size()), g_totals.water);
    g_totals.standard += standard;
    g_totals.layers += layers;
    g_totals.foliage += foliage;
    g_totals.failed += failed;
    ::renddx9abi::logf("StaticMesh import: %s -> %u standard, %u retail layers, %u foliage, %u not made; "
                       "totals %u, %u, %u, %u",
                       t.m_name.c_str(), standard, layers, foliage, failed, g_totals.standard, g_totals.layers,
                       g_totals.foliage, g_totals.failed);
}

uint32_t staticVariant(const geom::StaticMeshTemplate& t, unsigned int geom, unsigned int lod, bool chosen)
{
    const StaticTemplate& imported = t.m_import;
    if (geom >= imported.firstVariant.size() || geom >= t.m_materials.size() || lod >= t.m_materials[geom].size())
        return ~0u;
    if (!chosen && geom < imported.generatedVariant.size() && imported.generatedVariant[geom] != ~0u)
        return imported.generatedVariant[geom];
    return imported.firstVariant[geom] + lod;
}

void staticRoadSync(const geom::StaticMeshTemplate& t, StaticInstance& instance, const float* m)
{
    if (!t.m_import.roadMesh)
        return;
    const float transform[12] = {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[12], m[13], m[14]};
    if (instance.road && std::memcmp(transform, instance.roadPlaced, sizeof(transform)) == 0)
        return;
    overlay::removeWriter(instance.road);
    // After every compiled road (whose orders are their templates' priorities, Adapter/Roads.cpp).
    instance.road = overlay::addWriter(t.m_import.roadMesh, transform, int64_t(1) << 62);
    std::memcpy(instance.roadPlaced, transform, sizeof(transform));
}

void staticWaterBody(StaticInstance& instance, const float* m)
{
    if (instance.waterBody)
        water::setBodyHeight(instance.waterBody, m[13]);
    else
        instance.waterBody = water::addBody(m[13]);
}

void staticInstanceRelease(StaticInstance& instance)
{
    gpuscene::removeInstance(instance.id);
    instance.id = gpuscene::InstanceId();
    water::removeBody(instance.waterBody);
    instance.waterBody = water::BodyId();
    overlay::removeWriter(instance.road);
    instance.road = overlay::WriterId();
}

void staticRelease(geom::StaticMeshTemplate& t)
{
    gpuscene::removeMesh(t.m_import.mesh);
    t.m_import.mesh = gpuscene::MeshId();
    overlay::removeMesh(t.m_import.roadMesh);  // and its writers
    t.m_import.roadMesh = overlay::MeshId();
    std::vector<uint32_t>().swap(t.m_import.firstVariant);
    std::vector<uint32_t>().swap(t.m_import.generatedVariant);
    std::vector<std::vector<float>>().swap(t.m_import.levelErrors);
    std::vector<float>().swap(t.m_import.positions);
    for (StaticPart& part : t.m_import.parts)
        material::destroy(part.instance);
    // Freed, not only cleared: the template's storage is released without running its destructor.
    std::vector<StaticPart>().swap(t.m_import.parts);
    live().erase(&t);
}

void refresh()
{
    // The water surfaces follow the terrain's water settings (M5.11).
    if (waterGeneration() != g_waterSeen)
    {
        g_waterSeen = waterGeneration();
        for (geom::StaticMeshTemplate* t : live())
            if (t->m_isWater)
                for (StaticPart& part : t->m_import.parts)
                {
                    translate(*t, part);
                    gpuscene::setMaterial(t->m_import.mesh, part.scenePart, part.instance);
                    for (const StaticPart::Level& level : part.levels)
                        gpuscene::setMaterial(t->m_import.mesh, level.scenePart, part.instance);
                }
    }
    const uint32_t images = texture::images();
    if (images == g_imagesSeen)
        return;
    g_imagesSeen = images;
    uint32_t parts = 0, glossMasked = 0;
    bool roads = false;
    for (geom::StaticMeshTemplate* t : live())
    {
        roads = roads || static_cast<bool>(t->m_import.roadMesh);
        for (StaticPart& part : t->m_import.parts)
        {
            translate(*t, part);
            if (part.material && readSource(*t, *part.material).glossFromDetail)
                ++glossMasked;
            gpuscene::setMaterial(t->m_import.mesh, part.scenePart, part.instance);
            for (const StaticPart::Level& level : part.levels)
                gpuscene::setMaterial(t->m_import.mesh, level.scenePart, part.instance);
            ++parts;
        }
    }
    // The road surfaces' blocks changed in place: the overlay redraws (M5.7).
    if (roads)
        overlay::invalidate();
    static uint32_t refreshes = 0;
    if (parts && ++refreshes <= 4)
    {
        std::fprintf(stderr,
                     "[rend-vk] import: textures got images; %u static-mesh material instances rebuilt, %u with "
                     "their gloss from the detail map's alpha%s\n",
                     parts, glossMasked, refreshes == 4 ? " (further ones are not logged)" : "");
        std::fflush(stderr);
    }
}

} // namespace retail
} // namespace rendvk
