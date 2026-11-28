// rend-rewrite M3.5: the retail import of static meshes; see StaticMesh.h. Built into the renderer
// image, where the template types live.
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/StaticMeshTemplate.h"
#include "../../BF2/RendDX9/Texture.h"

#include "StaticMesh.h"
#include "StaticLayersBlock.h"

#include "../D3D9Off/Bridge.h"
#include "../Material/Standard.h"
#include "../Scene/Scene.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <cctype>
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

// Roughness and metalness by the material's texture paths (decision 11). Retail's gloss is a
// specular-strength mask, so nothing in the content gives either; vanilla's static textures are
// mostly shared atlases, so the classes are coarse. The first pattern found in the base texture's
// path, else the detail texture's, else the template's, wins. Tuned by eye.
struct SurfaceClass
{
    const char* pattern;
    float roughness;
    float metalness;
};
const SurfaceClass kClasses[] = {
    {"glass", 0.08f, 0.0f},    {"mirror", 0.08f, 0.0f},    {"water", 0.08f, 0.0f},
    {"tarmac", 0.85f, 0.0f},   {"road", 0.85f, 0.0f},      {"rock", 0.9f, 0.0f},
    {"stone", 0.9f, 0.0f},     {"concrete", 0.85f, 0.0f},  {"vegitation", 0.8f, 0.0f},
    {"carrier", 0.55f, 0.0f},  {"hull", 0.55f, 0.0f},      {"vehicles", 0.55f, 0.0f},
    {"wreck", 0.6f, 0.0f},     {"train", 0.6f, 0.0f},
};
const SurfaceClass kDefaultClass = {"", 0.75f, 0.0f};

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
};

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
    d.roughness[0] = d.roughness[1] = c.roughness;
    d.metalness = c.metalness;
    d.texcoordSet = 0;
    d.detailTexcoordSet = static_cast<uint8_t>(s.detailSet > 0 ? s.detailSet : 0);
    d.state.alpha = s.cutout ? material::AlphaMode::cutout : material::AlphaMode::opaque;
    return d;
}

gpu::StaticLayers layersBlock(const geom::StaticMeshTemplate& t, const Source& s)
{
    const SurfaceClass& c = surfaceClass(s.paths);
    gpu::StaticLayers b{};
    b.surface = {c.roughness, c.metalness, 0.5f, 1.0f};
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

// Makes the part's instance, or rebuilds the block of the one it has. An instance of the other
// model is made again (it cannot happen while the template lives, since the model follows what the
// material names, but it costs nothing to keep right).
void translate(const geom::StaticMeshTemplate& t, StaticPart& part)
{
    const Source s = readSource(t, *part.material);
    const material::ModelId model = usesLayers(s) ? layersModel() : material::standard::model();
    if (part.instance && material::model(part.instance) != model)
    {
        material::destroy(part.instance);
        part.instance = material::Instance();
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
    uint32_t failed = 0;
};
Totals g_totals;

// Registers the template as a scene mesh: its parts in the order of its material tree (geom, lod,
// material), each lod's materials one variant with the lod's bounds.
void registerMesh(geom::StaticMeshTemplate& t)
{
    StaticTemplate& imported = t.m_import;
    gpuscene::removeMesh(imported.mesh);
    imported.mesh = gpuscene::MeshId();
    imported.firstVariant.clear();
    std::vector<gpuscene::Part> parts;
    std::vector<gpuscene::Variant> variants;
    for (size_t g = 0; g < t.m_materials.size(); ++g)
    {
        imported.firstVariant.push_back(static_cast<uint32_t>(variants.size()));
        for (size_t l = 0; l < t.m_materials[g].size(); ++l)
        {
            gpuscene::Variant v;
            v.firstPart = static_cast<uint32_t>(parts.size());
            for (const geom::StaticMeshMaterial& m : t.m_materials[g][l])
            {
                const auto it = std::lower_bound(
                    imported.parts.begin(), imported.parts.end(), &m,
                    [](const StaticPart& p, const geom::StaticMeshMaterial* key) { return p.material < key; });
                if (it == imported.parts.end() || it->material != &m)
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
                const geom::MeshBounds& b = t.m_geoms[g].lods[l].bounds;
                v.boundsMin[0] = b.min.x;
                v.boundsMin[1] = b.min.y;
                v.boundsMin[2] = b.min.z;
                v.boundsMax[0] = b.max.x;
                v.boundsMax[1] = b.max.y;
                v.boundsMax[2] = b.max.z;
            }
            variants.push_back(v);
        }
    }
    if (parts.empty())
        return;
    gpuscene::MeshDesc desc;
    desc.geometry = &t.m_gpuGeometry;
    desc.parts = parts.data();
    desc.partCount = static_cast<uint32_t>(parts.size());
    desc.variants = variants.data();
    desc.variantCount = static_cast<uint32_t>(variants.size());
    desc.name = t.m_name.c_str();
    imported.mesh = gpuscene::addMesh(desc);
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

void staticMaterials(geom::StaticMeshTemplate& t)
{
    StaticTemplate& imported = t.m_import;
    if (imported.parts.empty())
        return;
    uint32_t standard = 0, layers = 0, failed = 0;
    for (StaticPart& part : imported.parts)
    {
        translate(t, part);
        if (!part.instance)
            ++failed;
        else if (material::model(part.instance) == layersModel())
            ++layers;
        else
            ++standard;
    }
    live().insert(&t);
    registerMesh(t);
    g_totals.standard += standard;
    g_totals.layers += layers;
    g_totals.failed += failed;
    ::renddx9abi::logf("StaticMesh import: %s -> %u standard, %u retail layers, %u not made; totals %u, %u, %u",
                       t.m_name.c_str(), standard, layers, failed, g_totals.standard, g_totals.layers,
                       g_totals.failed);
}

uint32_t staticVariant(const geom::StaticMeshTemplate& t, unsigned int geom, unsigned int lod)
{
    const StaticTemplate& imported = t.m_import;
    if (geom >= imported.firstVariant.size() || geom >= t.m_materials.size() || lod >= t.m_materials[geom].size())
        return ~0u;
    return imported.firstVariant[geom] + lod;
}

void staticInstanceRelease(StaticInstance& instance)
{
    gpuscene::removeInstance(instance.id);
    instance.id = gpuscene::InstanceId();
}

void staticRelease(geom::StaticMeshTemplate& t)
{
    gpuscene::removeMesh(t.m_import.mesh);
    t.m_import.mesh = gpuscene::MeshId();
    std::vector<uint32_t>().swap(t.m_import.firstVariant);
    for (StaticPart& part : t.m_import.parts)
        material::destroy(part.instance);
    // Freed, not only cleared: the template's storage is released without running its destructor.
    std::vector<StaticPart>().swap(t.m_import.parts);
    live().erase(&t);
}

void refresh()
{
    const uint32_t images = texture::images();
    if (images == g_imagesSeen)
        return;
    g_imagesSeen = images;
    uint32_t parts = 0;
    for (geom::StaticMeshTemplate* t : live())
        for (StaticPart& part : t->m_import.parts)
        {
            translate(*t, part);
            gpuscene::setMaterial(t->m_import.mesh, part.scenePart, part.instance);
            ++parts;
        }
    static uint32_t refreshes = 0;
    if (parts && ++refreshes <= 4)
    {
        std::fprintf(stderr, "[rend-vk] import: textures got images; %u static-mesh material instances rebuilt%s\n", parts,
                     refreshes == 4 ? " (further ones are not logged)" : "");
        std::fflush(stderr);
    }
}

} // namespace retail
} // namespace rendvk
