// rend-rewrite M5.6: the engine adapter's undergrowth, the Vulkan build's UndergrowthSystem. Retail
// layer (README, Rules). Design: docs/rend-rewrite/ (M5.6).
//
// The Vulkan flavour replaces the retail undergrowth's translation units (Geom/UndergrowthSystem.cpp,
// UndergrowthSystemLoad.cpp and UndergrowthSystemRender.cpp) with this one. It defines the class
// Geom/UndergrowthSystem.h declares, so the engine finds the object where it did: made by its
// factory, loaded by Undergrowth.load, its console rows (UndergrowthSystemConsole.cpp, which stays)
// and the video options' view-distance scale on the same fields, unloaded at the level's unload.
//
// The load reads what retail reads, through the same bodies (UndergrowthConfig.inc,
// UndergrowthLoadShared.inc): Undergrowth.cfg's settings, materials and types, Undergrowth.dat's
// meshes, the atlas's first page and Undergrowth.raw's material ids. It then hands the native scatter
// (Scatter/Scatter.h) what it needs (M5 decisions 3 and 14):
//
// - one GPU-scene mesh holding every type's mesh, a variant each, drawn with one foliage surface
//   over the atlas, cut out at the level's AlphaRef; the types' vertices with up normals (turned onto
//   the ground by each plant's placement) read as volume normals, their sway as wind weights, and
//   Skew baked in (the top corners raised from the bottom ones by the type's height);
// - one layer per material that has types: a density map of the material's texels (1 where
//   Undergrowth.raw holds its id), placed as retail's worldToDensityCell reads the map, and its
//   types with retail's density as a plain density (the lattice's floor(sqrt(d) * cell)^2 points
//   per cell), its size range, its slope range, standing on the ground's normal as retail rebases
//   it, and its TerrainColorScale as its ground tint;
// - each frame (render) the settings: the view distance times its scale as the range, thinning
//   over its last ViewDistanceFadeScale, on while the renderer's drawUndergrowth switch and the
//   console's enabled are; and the ground's inputs from the terrain import.
//
// The density queries (getTypeHeightAt, getGrassHeightAbove) are retail's, from the same bodies
// (UndergrowthShared.inc), on the density map kept here. What is not native: retail's cells,
// patches, patch buffers, its effect and its wind waves' upload (the wind is native, M5.4). A level
// without Undergrowth.dat would need the editor's rebuild, which is logged and not done.
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/EngineFile.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/HostFileAbi.h"
#include "../../RendDX9Abi/PluginAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"
#include "../../BF2/Core/StringUtil.h"
#include "../../BF2/Geom/LcgRandom.h"
#include "../../BF2/Geom/Terrain.h"
#include "../../BF2/Geom/UndergrowthSystem.h"
#include "../../BF2/IO/Tokenizer.h"
#include "../../BF2/Physics/Heightmap.h"
#include "../../BF2/Physics/HeightmapCluster.h"
#include "../../BF2/RendDX9/RendDX9Base.h"
#include "../../BF2/RendDX9/Texture.h"
#include "../../BF2/RendDX9/TextureAtlas/TextureAtlas.h"
#if (defined(__APPLE__) || defined(BF2_NATIVE_X87))
#include "../../BF2/Platform/X87Compat.h"
#endif

#include "../D3D9Off/Bridge.h"
#include "../GpuScene/GpuScene.h"
#include "../Import/Terrain.h"
#include "../Material/Foliage.h"
#include "../Mesh/Mesh.h"
#include "../Scatter/Scatter.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

namespace dice {
namespace hfe {
namespace geom {

namespace {
#include "../../BF2/Geom/UndergrowthLoadHelpers.inc"  // the tokenizer reads, clamp, joins, cluster, files
} // anonymous namespace

#include "../../BF2/Geom/UndergrowthShared.inc"      // the object, small slots and density queries
#include "../../BF2/Geom/UndergrowthLoadShared.inc"  // the type constructor, sway tables, Undergrowth.dat

namespace {

namespace gs = ::rendvk::gpuscene;
namespace sc = ::rendvk::scatter;

void logf(const char* format, ...)
{
    std::fputs("[rend-vk] undergrowth: ", stderr);
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

// The renderer's drawUndergrowth switch (RendererConsole.cpp, 0x6A6; the world half's sw(1702)).
constexpr unsigned int kDrawUndergrowth = 0x6A6u;

// Retail's cells: PatchSubdivide is always 15 (the cfg's value is read and discarded).
constexpr float kRetailSubdivide = 15.0f;

// The leaves' look, as the trees' (Import/StaticMesh.cpp, foliageDesc), by eye.
constexpr float kRoughness = 0.8f;
constexpr float kSpecularOcclusion = 0.4f;
constexpr float kTransmissionStrength = 0.35f;
// The wind's flutter at a blade's top, metres per unit of strength.
constexpr float kFlutter = 0.02f;

// The native objects of one undergrowth.
struct Native
{
    rendvk::mesh::Geometry geometry;
    gs::MeshId mesh;
    rendvk::material::Instance material;
    std::vector<rendvk::gfx::Texture> densities;
    std::vector<sc::LayerId> layers;
    uint32_t imagesSeen = 0;
    sc::Settings applied;
    bool built = false;
};

std::unordered_map<const UndergrowthSystem*, Native>& natives()
{
    static std::unordered_map<const UndergrowthSystem*, Native> n;
    return n;
}

uint16_t toHalf(float f)
{
    uint32_t x;
    std::memcpy(&x, &f, sizeof(x));
    const uint32_t sign = (x >> 16) & 0x8000u;
    const int32_t exponent = int32_t((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t mantissa = x & 0x7FFFFFu;
    if (exponent <= 0)
        return uint16_t(sign);
    if (exponent >= 31)
        return uint16_t(sign | 0x7C00u);
    uint32_t h = sign | (uint32_t(exponent) << 10) | (mantissa >> 13);
    if (mantissa & 0x1000u)
        ++h;
    return uint16_t(h);
}

rendvk::material::foliage::Desc foliageDesc(rendvk::gfx::Texture atlas, float alphaRef)
{
    rendvk::material::foliage::Desc d;
    d.name = "undergrowth";
    d.baseColour = atlas;
    d.roughness[0] = d.roughness[1] = kRoughness;
    d.specularOcclusion = kSpecularOcclusion;
    d.transmissionColour[0] = 1.0f;
    d.transmissionColour[1] = 1.0f;
    d.transmissionColour[2] = 0.6f;
    d.transmissionStrength = kTransmissionStrength;
    d.volumeNormals = true;
    d.alphaCutoff = alphaRef;
    d.state = rendvk::material::foliage::Desc::defaultState();
    return d;
}

void releaseNative(Native& n)
{
    for (sc::LayerId layer : n.layers)
        sc::removeLayer(layer);
    n.layers.clear();
    if (n.mesh)
        gs::removeMesh(n.mesh);
    n.mesh = gs::MeshId();
    rendvk::mesh::release(n.geometry);
    rendvk::material::destroy(n.material);
    n.material = rendvk::material::Instance();
    if (rendvk::gfx::Device* const device = rendvk::bridge::device())
        for (rendvk::gfx::Texture t : n.densities)
            device->destroy(t);
    n.densities.clear();
    n.built = false;
}

} // anonymous namespace

// The adapter's own: the geometry, mesh, material and layers, built from what load() read.
void UndergrowthSystem::rebuildPatches(bool, float)
{
    Native& n = natives()[this];
    releaseNative(n);
    rendvk::gfx::Device* const device = rendvk::bridge::device();
    if (!device || !m_densityMap || m_materials.empty())
        return;

    // The types' meshes, one after another: position, up normal, atlas coordinates, wind weights.
    struct Vertex
    {
        float position[3];
        int16_t normal[4];
        float uv[2];
        uint16_t foliage[4];
    };
    static_assert(sizeof(Vertex) == 36, "the undergrowth vertex");
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<gs::Part> parts;
    std::vector<gs::Variant> variants;
    std::vector<float> radii;
    struct TypeRef
    {
        const UndergrowthMaterial* material;
        const UndergrowthType* type;
        uint32_t variant;
    };
    std::vector<TypeRef> refs;
    uint32_t skews = 0;
    for (const UndergrowthMaterial& material : m_materials)
        for (const UndergrowthType& type : material.types)
        {
            if (type.vertices.empty() || type.indices.empty())
                continue;
            const uint32_t base = static_cast<uint32_t>(vertices.size());
            std::vector<Vertex> own(type.vertices.size());
            float boundsMin[3] = {1e30f, 1e30f, 1e30f}, boundsMax[3] = {-1e30f, -1e30f, -1e30f};
            for (size_t i = 0; i < type.vertices.size(); ++i)
            {
                const UndergrowthVertex& v = type.vertices[i];
                Vertex& o = own[i];
                o.position[0] = v.position.x;
                o.position[1] = v.position.y;
                o.position[2] = v.position.z;
                o.normal[0] = 0;
                o.normal[1] = 32767;
                o.normal[2] = 0;
                o.normal[3] = 0;
                o.uv[0] = float(v.texCoord[0]) / 32767.0f;
                o.uv[1] = float(v.texCoord[1]) / 32767.0f;
            }
            // Skew: the top corners of the two cards are the bottom ones raised by the type's
            // height, as retail's buildPatch copies them per plant (there in world y after the
            // ground's basis; here along the mesh's up).
            if (type.skew && own.size() >= 8)
            {
                const int top[4] = {2, 3, 6, 7}, bottom[4] = {1, 0, 5, 4};
                for (int k = 0; k < 4; ++k)
                {
                    std::memcpy(own[top[k]].position, own[bottom[k]].position, sizeof(own[0].position));
                    own[top[k]].position[1] += type.size.y;
                }
                ++skews;
            }
            float reach2 = 0.0f, bendMax = 0.0f;
            for (size_t i = 0; i < own.size(); ++i)
            {
                Vertex& o = own[i];
                // Retail's sway: 0 at the root, TypeSwayScale at the top, times SwayScale.
                const float sway = type.typeSwayScale > 0.0f ? type.vertices[i].sway / type.typeSwayScale : 0.0f;
                const float bend = type.vertices[i].sway * m_swayScale;
                o.foliage[0] = toHalf(bend);
                o.foliage[1] = toHalf(kFlutter * sway);
                o.foliage[2] = toHalf(1.0f);
                o.foliage[3] = toHalf(0.0f);
                bendMax = std::max(bendMax, bend + kFlutter * sway);
                for (int c = 0; c < 3; ++c)
                {
                    boundsMin[c] = std::min(boundsMin[c], o.position[c]);
                    boundsMax[c] = std::max(boundsMax[c], o.position[c]);
                }
                reach2 = std::max(reach2, o.position[0] * o.position[0] + o.position[1] * o.position[1] +
                                              o.position[2] * o.position[2]);
            }
            vertices.insert(vertices.end(), own.begin(), own.end());
            gs::Part part;
            part.firstIndex = static_cast<uint32_t>(indices.size());
            part.indexCount = static_cast<uint32_t>(type.indices.size());
            part.vertexOffset = static_cast<int32_t>(base);
            indices.insert(indices.end(), type.indices.begin(), type.indices.end());
            gs::Variant variant;
            variant.firstPart = static_cast<uint32_t>(parts.size());
            variant.partCount = 1;
            for (int c = 0; c < 3; ++c)
            {
                variant.boundsMin[c] = boundsMin[c] - bendMax;
                variant.boundsMax[c] = boundsMax[c] + bendMax;
            }
            parts.push_back(part);
            refs.push_back(TypeRef{&material, &type, static_cast<uint32_t>(variants.size())});
            variants.push_back(variant);
            radii.push_back(std::sqrt(reach2) + bendMax);
        }
    if (parts.empty())
    {
        logf("no type has a mesh; nothing to scatter");
        return;
    }

    rendvk::mesh::Stream& stream = n.geometry.streams[0];
    stream = rendvk::mesh::Stream();
    stream.add(rendvk::mesh::Usage::position, 0, rendvk::gfx::VertexElement::float3, 0);
    stream.add(rendvk::mesh::Usage::normal, 0, rendvk::gfx::VertexElement::short4n, 12);
    stream.add(rendvk::mesh::Usage::texcoord, 0, rendvk::gfx::VertexElement::float2, 20);
    stream.add(rendvk::mesh::Usage::foliage, 0, rendvk::gfx::VertexElement::half4, 28);
    uint64_t size = 0;
    rendvk::mesh::place(stream, size, static_cast<uint32_t>(vertices.size()), sizeof(Vertex));
    n.geometry.vertices = rendvk::mesh::upload(vertices.data(), size, "undergrowth");
    n.geometry.indices = rendvk::mesh::upload(indices.data(), 2ull * indices.size(), "undergrowth");
    n.geometry.vertexCount = static_cast<uint32_t>(vertices.size());
    n.geometry.indexCount = static_cast<uint32_t>(indices.size());
    if (!n.geometry.vertices || !n.geometry.indices)
    {
        logf("the meshes could not be uploaded");
        releaseNative(n);
        return;
    }

    n.material = rendvk::material::foliage::create(foliageDesc(rendvk::texture::of(m_atlasTexture), m_alphaRef));
    n.imagesSeen = rendvk::texture::images();
    for (gs::Part& part : parts)
        part.material = n.material;
    gs::MeshDesc desc;
    desc.geometry = &n.geometry;
    desc.parts = parts.data();
    desc.partCount = static_cast<uint32_t>(parts.size());
    desc.variants = variants.data();
    desc.variantCount = static_cast<uint32_t>(variants.size());
    desc.name = "undergrowth";
    n.mesh = gs::addMesh(desc);
    if (!n.mesh)
    {
        releaseNative(n);
        return;
    }

    // Retail's lattice as a plain density: floor(sqrt(d) * cell)^2 points per cell of `cell` metres.
    const Terrain* const t = terrain();
    const float cell = t ? static_cast<float>(t->m_patchSize) * t->m_primaryWorldScale.x / kRetailSubdivide : 0.0f;

    // The density maps: texel (c, r) of the map is retail's density texel (c, r), which covers
    // world x from (c - width / 2) / invScale (worldToDensityCell), so its centre is half a texel in.
    const float spacingX = m_invHeightmapScale.x > 0.0f ? 1.0f / m_invHeightmapScale.x : 1.0f;
    const float spacingZ = m_invHeightmapScale.z > 0.0f ? 1.0f / m_invHeightmapScale.z : 1.0f;
    sc::Map placement;
    placement.originX = (0.5f - float(static_cast<unsigned int>(m_densityWidth) >> 1)) * spacingX;
    placement.originZ = (0.5f - float(static_cast<unsigned int>(m_densityHeight) >> 1)) * spacingZ;
    placement.spacingX = spacingX;
    placement.spacingZ = spacingZ;
    const size_t texels = size_t(m_densityWidth) * size_t(m_densityHeight);
    std::vector<uint8_t> texelsOf(texels);
    uint32_t typeCount = 0;
    for (const UndergrowthMaterial& material : m_materials)
    {
        std::vector<sc::Type> types;
        for (const TypeRef& ref : refs)
        {
            if (ref.material != &material)
                continue;
            const UndergrowthType& type = *ref.type;
            sc::Type st;
            st.mesh = n.mesh;
            st.variant = ref.variant;
            st.radius = radii[ref.variant];
            const float lattice = cell > 0.0f ? std::floor(std::sqrt(type.density) * cell) : 0.0f;
            st.density = cell > 0.0f ? lattice * lattice / (cell * cell) : type.density;
            st.scale[0] = type.randomSizeScale.x;
            st.scale[1] = type.randomSizeScale.y;
            st.slope[0] = type.slopeRange.x;
            st.slope[1] = type.slopeRange.y;
            st.normalAlign = 1.0f;
            st.groundTint = type.terrainColorScale;
            types.push_back(st);
        }
        if (types.empty())
            continue;
        uint32_t covered = 0;
        for (size_t i = 0; i < texels; ++i)
        {
            texelsOf[i] = m_densityMap[i] == material.id ? 255u : 0u;
            covered += texelsOf[i] != 0;
        }
        if (!covered)
            continue;
        // The densest disc of the view distance (unscaled: the video options only shrink it),
        // approximated by the square around it, from an integral image of the material's texels.
        float peak = 1.0f;
        {
            const int w = m_densityWidth, h = m_densityHeight;
            const int r = std::max(1, static_cast<int>(std::ceil(m_viewDistance / spacingX)));
            std::vector<uint32_t> sum(size_t(w + 1) * size_t(h + 1), 0u);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    sum[size_t(y + 1) * (w + 1) + x + 1] = (texelsOf[size_t(y) * w + x] != 0) + sum[size_t(y) * (w + 1) + x + 1] +
                                                           sum[size_t(y + 1) * (w + 1) + x] - sum[size_t(y) * (w + 1) + x];
            uint32_t best = 0;
            for (int y = 0; y < h; y += 2)
                for (int x = 0; x < w; x += 2)
                {
                    const int x0 = std::max(0, x - r), x1 = std::min(w, x + r + 1);
                    const int y0 = std::max(0, y - r), y1 = std::min(h, y + r + 1);
                    const uint32_t n = sum[size_t(y1) * (w + 1) + x1] - sum[size_t(y0) * (w + 1) + x1] -
                                       sum[size_t(y1) * (w + 1) + x0] + sum[size_t(y0) * (w + 1) + x0];
                    best = std::max(best, n);
                }
            peak = std::min(1.0f, float(best) / float((2 * r + 1) * (2 * r + 1)));
        }
        rendvk::gfx::TextureDesc td;
        td.format = rendvk::gfx::Format::r8Unorm;
        td.width = static_cast<uint32_t>(m_densityWidth);
        td.height = static_cast<uint32_t>(m_densityHeight);
        const std::string name = "undergrowth density: " + material.name;
        td.name = name.c_str();
        rendvk::gfx::Texture texture = device->createTexture(td);
        if (!texture || !device->upload(texture, 0, 0, texelsOf.data()))
        {
            device->destroy(texture);
            logf("the density map of %s could not be made", material.name.c_str());
            continue;
        }
        n.densities.push_back(texture);
        sc::LayerDesc ld;
        ld.density = placement;
        ld.density.texture = texture;
        ld.peakCoverage = peak;
        ld.types = types.data();
        ld.typeCount = static_cast<uint32_t>(types.size());
        ld.name = material.name.c_str();
        const sc::LayerId layer = sc::addLayer(ld);
        if (layer)
        {
            n.layers.push_back(layer);
            typeCount += ld.typeCount;
        }
    }
    n.built = true;
    logf("%u types in %zu layers, %zu vertices, %zu indices, %u skewed; density maps %dx%d at %.2f m, cells "
         "of %.2f m; view distance %.0f m",
         typeCount, n.layers.size(), vertices.size(), indices.size(), skews, m_densityWidth, m_densityHeight, spacingX,
         cell, m_viewDistance);
}

// PE 0x1014B8F0's reads, then the native objects (rebuildPatches above).
void UndergrowthSystem::load(const std::string& levelPathArgument)
{
    std::string levelPath(levelPathArgument);
    if (m_loadStarted)
        clear();
    m_loadStarted = true;
    m_levelPath = levelPath;  // the adapter's reload reads it again

    initSwayTables();

    #include "../../BF2/Geom/UndergrowthConfig.inc"  // Undergrowth.cfg

    const int savedMipClass = dx9rend::textureManagerSwapDefaultMipClass(8);
    const bool dat = loadDat(levelPath);
    if (dat)
        dx9rend::textureAtlasLoadTAI(m_atlas, concat(levelPath, "UndergrowthAtlas.tai"));
    dx9rend::textureManagerSwapDefaultMipClass(savedMipClass);
    if (!dat)
    {
        logf("%sUndergrowth.dat is missing; the editor's rebuild is not done in the Vulkan build", levelPath.c_str());
        return;
    }

    // The grass texture: the atlas's first page, referenced as retail's load does.
    std::vector<dx9rend::EngineTexture*> pages;
    dx9rend::textureAtlasCollectPages(m_atlas, pages);
    if (m_atlasTexture)
        dx9rend::textureReleaseRef(m_atlasTexture);
    m_atlasTexture = pages.empty() ? 0 : pages[0];
    if (m_atlasTexture)
        dx9rend::textureAddRef(m_atlasTexture);

    // The density map, sized from the primary heightmap, as retail's load reads it.
    m_heightmap = heightmapCluster()->getPrimaryHeightmap();
    int sizeX = 0;
    int sizeZ = 0;
    m_heightmap->getSize(sizeX, sizeZ);
    m_densityWidth = sizeX;
    m_densityHeight = sizeZ;
    const Vec3& scale = m_heightmap->getScale();
    m_invHeightmapScale.x = 1.0f / scale.x;
    m_invHeightmapScale.y = 1.0f / scale.y;
    m_invHeightmapScale.z = 1.0f / scale.z;
    m_densityMap = new unsigned char[static_cast<unsigned int>(m_densityWidth * m_densityHeight)];
    std::memset(m_densityMap, 0, static_cast<unsigned int>(m_densityWidth * m_densityHeight));
    if (::dice::hfe::fileManager->fileExists(renddx9abi::makeHostString(concat(levelPath, "Undergrowth.raw"))))
    {
        unsigned int bytesRead = 0;
        ::dice::hfe::fileManager->readFile(renddx9abi::makeHostString(concat(levelPath, "Undergrowth.raw")),
                                           m_densityMap, static_cast<unsigned int>(m_densityWidth * m_densityHeight),
                                           bytesRead);
    }
    if (const Terrain* const t = terrain())
        m_cellSize = static_cast<float>(t->m_patchSize) * t->m_primaryWorldScale.x / kRetailSubdivide;

    rebuildPatches(true, m_viewDistanceScale * m_viewDistance);
    m_loaded = true;
}

// The frame's one call (the world half, Scene/BF2RenderWorld.inc), where retail's render was: the
// material when the atlas got a new image, the settings and the ground's inputs, each compared.
void UndergrowthSystem::render(float)
{
    Native& n = natives()[this];
    if (!n.built)
        return;
    const uint32_t images = rendvk::texture::images();
    if (images != n.imagesSeen)
    {
        n.imagesSeen = images;
        rendvk::material::foliage::update(n.material, foliageDesc(rendvk::texture::of(m_atlasTexture), m_alphaRef));
    }
    sc::Settings s = sc::settings();
    s.range = m_viewDistance;
    s.rangeScale = m_viewDistanceScale;
    s.fadeStart = 1.0f - std::min(std::max(m_viewDistanceFadeScale, 0.0f), 1.0f);
    s.enabled = m_enabled && ::dice::hfe::dx9rend::rendererTailByte(kDrawUndergrowth) != 0;
    const sc::Settings held = sc::settings();
    if (s.range != held.range || s.rangeScale != held.rangeScale || s.fadeStart != held.fadeStart ||
        s.enabled != held.enabled)
        sc::setSettings(s);

    const rendvk::retail::TerrainGround g = rendvk::retail::terrainGround();
    sc::Ground ground;
    ground.colour.texture = g.colour.texture;
    ground.colour.originX = g.colour.originX;
    ground.colour.originZ = g.colour.originZ;
    ground.colour.spacingX = g.colour.spacingX;
    ground.colour.spacingZ = g.colour.spacingZ;
    ground.colourScale = g.colourScale;
    ground.baked.texture = g.baked.texture;
    ground.baked.originX = g.baked.originX;
    ground.baked.originZ = g.baked.originZ;
    ground.baked.spacingX = g.baked.spacingX;
    ground.baked.spacingZ = g.baked.spacingZ;
    ground.sunChannel = g.sunChannel;
    ground.skyChannel = g.skyChannel;
    sc::setGround(ground);
}

// The native objects, the atlas page's reference, the density map and the tables.
void UndergrowthSystem::clear()
{
    releaseNative(natives()[this]);
    if (m_atlasTexture)
        dx9rend::textureReleaseRef(m_atlasTexture);
    delete[] m_densityMap;
    m_densityMap = 0;
    m_materials.clear();
    m_loaded = false;
}

UndergrowthSystem::~UndergrowthSystem()
{
    if (m_loaded || natives().count(this))
        clear();
    natives().erase(this);
    if (m_atlas)
    {
        dx9rend::textureAtlasDtor(m_atlas);
        ::renddx9abi::engineFree(m_atlas);
    }
    reinterpret_cast<dx9rend::QueueProfiler*>(&m_profilerStat)->~QueueProfiler();
}

// Retail's reload, with the path the adapter's load kept.
void UndergrowthSystem::reload()
{
    if (!isLoaded())
        return;
    clear();
    load(m_levelPath);
}

// The level-unload sweep's call: clear, then every atlas page handed back to the texture cache, as
// retail's unload.
void UndergrowthSystem::unload()
{
    clear();
    if (!m_atlas)
        return;
    std::vector<dx9rend::EngineTexture*> pages;
    dx9rend::textureAtlasCollectPages(m_atlas, pages);
    dx9rend::textureAtlasReleaseAll(m_atlas);
    for (unsigned int i = 0; i < pages.size(); ++i)
        dx9rend::textureManagerEvictFromCache(pages[i]);
}

// The video options' simple shader: retail's patch buffers change stride; nothing native follows it.
void UndergrowthSystem::setSimpleShaderEnable(bool enable)
{
    m_simpleShaderEnable = enable;
}

} // namespace geom
} // namespace hfe
} // namespace dice
