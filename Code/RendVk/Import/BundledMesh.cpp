// rend-rewrite M3.11: the retail import of bundled meshes; see BundledMesh.h. Built into the
// renderer image, where the template types live.
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/BundledMeshTemplate.h"
#include "../../BF2/Geom/BundledMeshMaterial.h"
#include "../../BF2/Geom/BundledMeshStateManager.h"
#include "../../BF2/RendDX9/Texture.h"

#include "BundledMesh.h"

#include "../Lod/Lod.h"
#include "../Material/Standard.h"
#include "../Mesh/Mesh.h"
#include "../Scene/Scene.h"
#include "../Texture/Formats.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

namespace rendvk {
namespace retail {

namespace {

namespace geom = ::dice::hfe::geom;
namespace dx9rend = ::dice::hfe::dx9rend;

// The retail material kinds (BundledMeshMaterial::m_kind, readMaterials): opaque, alpha-blended
// (drawn two-sided without depth writes, finalizeMaterials) and alpha-tested.
constexpr int kKindBlended = 1;
constexpr int kKindAlphaTest = 2;

// Alpha-test references (finalizeMaterials): 127 of 255, and 15 of 255 for the colour-keyed
// technique (`alpha_test` with `colormapgloss`), which tests the colour's brightness since its
// alpha holds the gloss (RaShaderBM.fx, _HASDOT3ALPHATEST_).
constexpr float kAlphaRef = 127.0f / 255.0f;
constexpr float kBrightnessRef = 15.0f / 255.0f;

// Roughness and specular occlusion by the material's texture paths and its gloss (decision 11 as
// amended). Retail's gloss is a smoothness mask: the colour map's alpha with a `colormapgloss`
// technique, else the normal map's alpha, else the template's StaticGloss for the material
// (RaShaderBM.fx; getSpecularStaticGloss, 0.15 unless the content sets it, up to 4 for some
// windows, taken at most 1). A smooth surface is both glossier and less hidden by its small-scale
// geometry, so the gloss moves the roughness and the specular occlusion together, from each class's
// values at gloss 0 to those at gloss 1. Vanilla's bundled textures are one atlas per vehicle or
// weapon, so the classes are coarse; metalness is 0 (painted surfaces). Tuned by eye.
struct SurfaceClass
{
    const char* pattern;
    float roughness[2];  // at gloss 0 and 1
    float occlusion[2];  // the specular occlusion, likewise
};
const SurfaceClass kClasses[] = {
    {"glass", {0.08f, 0.08f}, {1.0f, 1.0f}},    {"window", {0.08f, 0.08f}, {1.0f, 1.0f}},
    {"scope", {0.08f, 0.08f}, {1.0f, 1.0f}},    {"zoom", {0.08f, 0.08f}, {1.0f, 1.0f}},
    {"wreck", {0.9f, 0.65f}, {0.3f, 0.7f}},     {"cockpit", {0.8f, 0.45f}, {0.4f, 1.0f}},
    {"handheld", {0.8f, 0.45f}, {0.35f, 1.0f}},
};
const SurfaceClass kDefaultClass = {"", {0.85f, 0.45f}, {0.4f, 1.0f}};

float mix(const float v[2], float t)
{
    return v[0] + (v[1] - v[0]) * t;
}

std::string lower(const char* s)
{
    std::string out(s ? s : "");
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out;
}

// The first pattern in the colour texture's path, else the template's path, wins.
const SurfaceClass& surfaceClass(const char* colour, const char* templatePath)
{
    const char* const paths[2] = {colour, templatePath};
    for (const char* p : paths)
    {
        if (!p || !*p)
            continue;
        const std::string path = lower(p);
        for (const SurfaceClass& c : kClasses)
            if (path.find(c.pattern) != std::string::npos)
                return c;
    }
    return kDefaultClass;
}

// The templates with imported instances, for bundledRefresh.
std::set<geom::BundledMeshTemplate*>& live()
{
    static std::set<geom::BundledMeshTemplate*> s;
    return s;
}

uint32_t g_imagesSeen = 0;  // texture::images() at the last refresh

void logf(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("[rend-vk] import: ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
    va_end(args);
}

short snorm16(float v)
{
    v = v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
    return static_cast<short>(std::floor(v * 32767.0f + 0.5f));
}

// What a retail material holds, read once.
struct Source
{
    gfx::Texture colour, normal, gi;
    bool gloss = false;        // `colormapgloss`: the colour map's alpha is the gloss
    bool normalGloss = false;  // else the normal map's alpha is, where its format has one
    float staticGloss = 0.15f; // else this constant, 0..1
    bool animated = false;     // `animated`: the texture coordinates are animated
    bool additive = false;     // `alpha_one`: the additive glows, glare sprites (M6.9)
    int kind = 0;
    bool brightnessKey = false;
    const char* colourPath = nullptr;
};

Source readSource(const geom::BundledMeshMaterial& m, float staticGloss)
{
    Source s;
    const geom::BundledMeshState* const state = m.m_state;
    s.kind = m.m_kind;
    if (!state)
        return s;
    const geom::BundledMeshState::TextureList& textures = state->m_textures;
    s.gloss = state->m_colorMapGloss != 0;
    s.animated = state->m_animated != 0;
    s.additive = state->m_alphaOne != 0;
    s.brightnessKey = state->m_alphaTest != 0;  // set only with colormapgloss (deriveFeatures)
    if (!textures.empty() && textures[0])
    {
        s.colour = texture::of(textures[0]);
        s.colourPath = textures[0]->name.c_str();
    }
    // The normal map is texture 1 when its name ends in _b.dds (BundledMeshStateManager::read); the
    // state manager leaves it unloaded at the lower shader qualities.
    if (state->m_normalMap && textures.size() > 1 && textures[1])
    {
        s.normal = texture::of(textures[1]);
        s.normalGloss = !s.gloss && texture::hasAlpha(textures[1]->format);
    }
    s.staticGloss = std::min(std::max(staticGloss, 0.0f), 1.0f);
    // The GI map: retail binds the last texture whenever a texture past the first is neither the
    // normal map nor the SpecularLUT (finalizeMaterials). Where that last texture is the LUT itself
    // (a non-_b map in slot 1), retail multiplies by the LUT; here there is no GI map then.
    if (state->m_extraMap && textures.size() > 1 && textures.back())
    {
        const std::string name = lower(textures.back()->name.c_str());
        if (name.find("specularlut") == std::string::npos)
            s.gi = texture::of(textures.back());
    }
    return s;
}

material::standard::Desc standardDesc(const geom::BundledMeshTemplate& t, const Source& s)
{
    const SurfaceClass& c = surfaceClass(s.colourPath, t.m_path.c_str());
    material::standard::Desc d;
    d.name = t.m_name.c_str();
    d.baseColour = s.colour;
    d.normal = s.normal;
    // The GI map multiplies retail's diffuse and specular light. Vanilla's are grey burn and grime
    // maps over the base colour's coordinates (mostly the wrecks'), so it darkens the base colour
    // here, in every light, as a detail colour on the same set.
    d.detailColour = s.gi;
    d.detailTexcoordSet = 0;
    if (s.gloss || s.normalGloss)
    {
        d.mask = s.gloss ? material::standard::Desc::Mask::baseAlpha : material::standard::Desc::Mask::normalAlpha;
        d.roughness[0] = c.roughness[0];
        d.roughness[1] = c.roughness[1];
        d.specularOcclusion[0] = c.occlusion[0];
        d.specularOcclusion[1] = c.occlusion[1];
    }
    else
    {
        d.roughness[0] = d.roughness[1] = mix(c.roughness, s.staticGloss);
        d.specularOcclusion[0] = d.specularOcclusion[1] = mix(c.occlusion, s.staticGloss);
    }
    d.metalness = 0.0f;
    if (s.animated && t.m_import.animatedTexcoords)
        d.animationSet = 1;
    if (s.kind == kKindBlended)
    {
        d.state.alpha = material::AlphaMode::blended;
        d.state.twoSided = true;
    }
    else if (s.kind == kKindAlphaTest)
    {
        d.state.alpha = material::AlphaMode::cutout;
        d.alphaFromBrightness = s.gloss && s.brightnessKey;
        d.alphaCutoff = d.alphaFromBrightness ? kBrightnessRef : kAlphaRef;
    }
    return d;
}

// Totals for the load log.
struct Totals
{
    uint32_t templates = 0;
    uint32_t standard = 0;
    uint32_t additive = 0;
    uint32_t failed = 0;
};
Totals g_totals;

// Makes the part's instance, or rebuilds the block of the one it has. The additive glows
// (`alpha_one`: light coronas that retail fades by a visibility ray) get no instance: they are glare
// sprites (M6.9, bundledMaterials).
void translate(const geom::BundledMeshTemplate& t, BundledPart& part)
{
    const Source s = readSource(*part.material, part.staticGloss);
    if (s.additive)
        return;
    const material::standard::Desc d = standardDesc(t, s);
    if (part.instance)
    {
        const material::State held = material::state(part.instance);
        if (held.alpha == d.state.alpha && held.twoSided == d.state.twoSided)
        {
            material::standard::update(part.instance, d);
            return;
        }
        material::destroy(part.instance);
    }
    part.instance = material::standard::create(d);
}

// Registers the template as a scene mesh: its parts in the order of its material tree, each lod
// one variant with the lod's bounds, and a geom with generated levels one more variant, its lod 0
// with them.
void registerMesh(geom::BundledMeshTemplate& t)
{
    BundledTemplate& imported = t.m_import;
    gpuscene::removeMesh(imported.mesh);
    imported.mesh = gpuscene::MeshId();
    imported.firstVariant.clear();
    imported.generatedVariant.clear();
    std::vector<gpuscene::Part> parts;
    std::vector<gpuscene::Variant> variants;
    std::vector<gpuscene::Level> levels;
    size_t next = 0;  // the template's parts, in tree order
    for (size_t g = 0; g < t.m_materials.size(); ++g)
    {
        imported.firstVariant.push_back(static_cast<uint32_t>(variants.size()));
        imported.generatedVariant.push_back(~0u);
        const size_t lod0 = next;
        for (size_t l = 0; l < t.m_materials[g].size(); ++l)
        {
            gpuscene::Variant v;
            v.firstPart = static_cast<uint32_t>(parts.size());
            for (size_t m = 0; m < t.m_materials[g][l].size() && next < imported.parts.size(); ++m, ++next)
            {
                BundledPart& it = imported.parts[next];
                it.scenePart = static_cast<uint32_t>(parts.size());
                gpuscene::Part part;
                part.firstIndex = it.firstIndex;
                part.indexCount = it.instance ? it.indexCount : 0;
                part.vertexOffset = it.vertexOffset;
                part.material = it.instance;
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

        const size_t levelCount = g < imported.levelErrors.size() ? imported.levelErrors[g].size() : 0;
        if (!levelCount || t.m_materials[g].empty())
            continue;
        gpuscene::Variant generated = variants[imported.firstVariant[g]];
        generated.firstLevel = static_cast<uint32_t>(levels.size());
        generated.levelCount = static_cast<uint32_t>(levelCount);
        const size_t lod0Parts = t.m_materials[g][0].size();
        for (size_t k = 0; k < levelCount; ++k)
        {
            gpuscene::Level level;
            level.firstPart = static_cast<uint32_t>(parts.size());
            level.error = imported.levelErrors[g][k];
            for (size_t p = lod0; p < lod0 + lod0Parts && p < imported.parts.size(); ++p)
            {
                BundledPart& it = imported.parts[p];
                if (k >= it.levels.size())
                    continue;
                it.levels[k].scenePart = static_cast<uint32_t>(parts.size());
                gpuscene::Part part;
                part.firstIndex = it.levels[k].firstIndex;
                part.indexCount = it.instance ? it.levels[k].indexCount : 0;
                part.vertexOffset = it.vertexOffset;
                part.material = it.instance;
                parts.push_back(part);
            }
            level.partCount = static_cast<uint32_t>(parts.size()) - level.firstPart;
            levels.push_back(level);
        }
        imported.generatedVariant[g] = static_cast<uint32_t>(variants.size());
        variants.push_back(generated);
    }
    if (parts.empty() || !t.m_gpuGeometry.vertices || !t.m_gpuGeometry.indices)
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

// Generates each geom's levels from its lod 0, appending them to `lists`. A part's vertices all
// name one part of the mesh and parts share no vertices, so a level never joins two parts, and each
// part keeps moving on its own.
void generateLevels(geom::BundledMeshTemplate& t, const uint16_t* indices, uint32_t count, std::vector<uint16_t>& lists)
{
    BundledTemplate& imported = t.m_import;
    imported.levelErrors.assign(t.m_materials.size(), std::vector<float>());
    if (imported.positions.size() < 3ull * t.m_vertexCount || t.m_vertexCount == 0)
        return;
    std::vector<uint16_t> generated;
    size_t first = 0;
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
                    BundledPart::Level pl;
                    pl.firstIndex = count + level.ranges[r].firstIndex;
                    pl.indexCount = level.ranges[r].indexCount;
                    imported.parts[first + r].levels.push_back(pl);
                }
            }
        }
        first += all;
    }
    lists.assign(indices, indices + count);
    lists.insert(lists.end(), generated.begin(), generated.end());
}

// The index in BundledTemplate::parts of geom `geom`'s first part (lod 0's first material).
size_t geomFirstPart(const geom::BundledMeshTemplate& t, uint32_t geom)
{
    size_t first = 0;
    for (size_t g = 0; g < geom && g < t.m_materials.size(); ++g)
        for (size_t l = 0; l < t.m_materials[g].size(); ++l)
            first += t.m_materials[g][l].size();
    return first;
}

// Records an additive part as a glow: its square's centre and half its larger side. Retail turns the
// square to face the camera, so a square that is not centred on part 0's origin, or not flat, is
// logged once; it is drawn about its centre, which then stays put in the part's space.
void addGlow(geom::BundledMeshTemplate& t, const BundledPart& part, uint32_t index, uint32_t geom)
{
    BundledGlow glow;
    glow.geom = geom;
    glow.part = index;
    const float* const b = part.bounds;
    float side = 0.0f, depth = 1e30f;
    for (int k = 0; k < 3; ++k)
    {
        glow.centre[k] = 0.5f * (b[k] + b[3 + k]);
        side = std::max(side, b[3 + k] - b[k]);
        depth = std::min(depth, b[3 + k] - b[k]);
    }
    glow.halfSize = 0.5f * side;
    const float offset = std::sqrt(glow.centre[0] * glow.centre[0] + glow.centre[1] * glow.centre[1] +
                                   glow.centre[2] * glow.centre[2]);
    if (offset > 0.01f * side || depth > 0.01f * side)
        logf("%s: a glow that is not a flat square about its origin (centre %.2f/%.2f/%.2f, %.2f m deep); drawn "
             "as a square of %.2f m about its centre", t.m_name.c_str(), glow.centre[0], glow.centre[1],
             glow.centre[2], depth, side);
    t.m_import.glows.push_back(glow);
}

} // namespace

void bundledVertices(geom::BundledMeshTemplate& t, const BundledFileLayout& layout)
{
    BundledTemplate& imported = t.m_import;
    mesh::Geometry& gpu = t.m_gpuGeometry;
    mesh::release(gpu);
    imported.positions.clear();
    imported.partBounds.clear();
    imported.animatedTexcoords = false;
    const uint32_t count = t.m_vertexCount;
    const uint32_t stride = t.m_vertexStride;
    const unsigned char* const source = static_cast<const unsigned char*>(t.m_vertexData);
    if (!source || !count)
        return;
    const auto fits = [stride](int offset, uint32_t bytes) { return offset >= 0 && uint32_t(offset) + bytes <= stride; };
    if (!fits(layout.position, 12) || !fits(layout.normal, 12) || !fits(layout.blendIndices, 4) ||
        !fits(layout.texcoord0, 8))
    {
        mesh::logNotLoaded(t.m_name.c_str(), "a vertex layout without position, normal, blend indices or texture "
                                             "coordinates");
        return;
    }
    const bool tangents = fits(layout.tangent, 12);
    const bool animated = fits(layout.texcoord1, 8);
    const uint32_t outStride = animated ? 52u : 40u;

    std::vector<unsigned char> out(size_t(count) * outStride, 0);
    imported.positions.resize(size_t(count) * 3);
    imported.partBounds.assign(256 * 6, 0.0f);
    for (size_t p = 0; p < 256; ++p)
        for (int i = 0; i < 3; ++i)
        {
            imported.partBounds[p * 6 + i] = 1e30f;
            imported.partBounds[p * 6 + 3 + i] = -1e30f;
        }
    uint32_t parts = 0;
    for (uint32_t v = 0; v < count; ++v)
    {
        const unsigned char* const in = source + size_t(v) * stride;
        unsigned char* const o = &out[size_t(v) * outStride];
        float position[3], normal[3], tangent[3] = {0.0f, 0.0f, 0.0f}, uv[2];
        std::memcpy(position, in + layout.position, sizeof(position));
        std::memcpy(normal, in + layout.normal, sizeof(normal));
        std::memcpy(uv, in + layout.texcoord0, sizeof(uv));
        if (tangents)
            std::memcpy(tangent, in + layout.tangent, sizeof(tangent));
        const unsigned char* const blend = in + layout.blendIndices;
        const unsigned char part = blend[0];

        std::memcpy(o, position, sizeof(position));
        short* const n = reinterpret_cast<short*>(o + 12);
        n[0] = snorm16(normal[0]);
        n[1] = snorm16(normal[1]);
        n[2] = snorm16(normal[2]);
        n[3] = 0;
        // The bitangent: retail's shader builds it as cross(tangent, normal) * (1 - 2 flip), with the
        // flip in the blend indices' third byte (RaShaderBM.fx), so the native sign is 2 flip - 1.
        short* const tg = reinterpret_cast<short*>(o + 20);
        tg[0] = snorm16(tangent[0]);
        tg[1] = snorm16(tangent[1]);
        tg[2] = snorm16(tangent[2]);
        tg[3] = blend[2] ? 32767 : -32767;
        std::memcpy(o + 28, uv, sizeof(uv));
        o[36] = part;
        if (animated)
        {
            std::memcpy(o + 40, in + layout.texcoord1, 8);
            o[48] = blend[3];
        }

        std::memcpy(&imported.positions[size_t(v) * 3], position, sizeof(position));
        float* const b = &imported.partBounds[size_t(part) * 6];
        for (int i = 0; i < 3; ++i)
        {
            b[i] = std::min(b[i], position[i]);
            b[3 + i] = std::max(b[3 + i], position[i]);
        }
        parts = std::max<uint32_t>(parts, uint32_t(part) + 1);
    }
    imported.partBounds.resize(size_t(parts) * 6);
    imported.animatedTexcoords = animated;

    mesh::Stream& stream = gpu.streams[0];
    stream = mesh::Stream();
    stream.add(mesh::Usage::position, 0, gfx::VertexElement::float3, 0);
    stream.add(mesh::Usage::normal, 0, gfx::VertexElement::short4n, 12);
    if (tangents)
        stream.add(mesh::Usage::tangent, 0, gfx::VertexElement::short4n, 20);
    stream.add(mesh::Usage::texcoord, 0, gfx::VertexElement::float2, 28);
    stream.add(mesh::Usage::joints, 0, gfx::VertexElement::ubyte4, 36);
    if (animated)
    {
        stream.add(mesh::Usage::texcoord, 1, gfx::VertexElement::float2, 40);
        stream.add(mesh::Usage::textureTransform, 0, gfx::VertexElement::ubyte4, 48);
    }
    uint64_t size = 0;
    mesh::place(stream, size, count, outStride);
    gpu.vertices = mesh::upload(out.data(), size, t.m_name.c_str());
    gpu.vertexCount = gpu.vertices ? count : 0;
    if (!gpu.vertices)
        stream = mesh::Stream();
}

void bundledIndices(geom::BundledMeshTemplate& t, const uint16_t* indices, uint32_t count)
{
    BundledTemplate& imported = t.m_import;
    mesh::Geometry& gpu = t.m_gpuGeometry;
    for (BundledPart& part : imported.parts)
        material::destroy(part.instance);
    imported.parts.clear();
    bool strips = false;
    for (size_t g = 0; g < t.m_materials.size(); ++g)
        for (size_t l = 0; l < t.m_materials[g].size(); ++l)
            for (size_t i = 0; i < t.m_materials[g][l].size(); ++i)
            {
                const geom::BundledMeshMaterial* const m = t.m_materials[g][l][i];
                BundledPart part;
                part.material = m;
                part.staticGloss = t.getSpecularStaticGloss(static_cast<int>(g), static_cast<int>(l),
                                                            static_cast<unsigned char>(i));
                if (m)
                {
                    part.vertexOffset = static_cast<int32_t>(m->m_vertexStart);
                    part.firstIndex = m->m_indexStart;
                    // MeshTemplate's lists: three indices per primitive. A blended material holds
                    // m_u2 index orders, sorted for views from around the mesh; the first is drawn.
                    part.indexCount = t.m_primitiveType == 4u ? m->m_primitiveCount * 3u : 0u;
                    strips = strips || t.m_primitiveType != 4u;
                    if (part.firstIndex + part.indexCount > count)
                        part.indexCount = 0;
                }
                imported.parts.push_back(part);
            }
    if (strips)
        logf("%s: not a triangle list (primitive type %u); not drawn", t.m_name.c_str(), t.m_primitiveType);

    // Each part's box over the vertices it reaches (M6.9: a glow's square), while the positions last.
    if (imported.positions.size() >= 3ull * t.m_vertexCount)
        for (BundledPart& part : imported.parts)
            for (uint32_t i = part.firstIndex; i < part.firstIndex + part.indexCount; ++i)
            {
                const int64_t v = int64_t(part.vertexOffset) + indices[i];
                if (v < 0 || uint64_t(v) >= t.m_vertexCount)
                    continue;
                const float* const p = &imported.positions[size_t(v) * 3];
                for (int k = 0; k < 3; ++k)
                {
                    part.bounds[k] = std::min(part.bounds[k], p[k]);
                    part.bounds[3 + k] = std::max(part.bounds[3 + k], p[k]);
                }
            }

    std::vector<uint16_t> lists;
    generateLevels(t, indices, count, lists);
    std::vector<float>().swap(imported.positions);
    const uint16_t* const upload = lists.empty() ? indices : lists.data();
    const uint32_t uploadCount = lists.empty() ? count : static_cast<uint32_t>(lists.size());
    if (gpu.vertices && uploadCount)
    {
        gpu.indices = mesh::upload(upload, 2ull * uploadCount, t.m_name.c_str());
        gpu.indexCount = gpu.indices ? uploadCount : 0;
    }
    if (gpu.indices)
        mesh::countLoad(gpu.vertices.size, gpu.indices.size);
    ::renddx9abi::logf("BundledMesh: %s -> %u vertices (%llu bytes), %u indices (%llu bytes), %u parts%s; %s",
                       t.m_name.c_str(), gpu.vertexCount, static_cast<unsigned long long>(gpu.vertices.size),
                       gpu.indexCount, static_cast<unsigned long long>(gpu.indices.size),
                       static_cast<unsigned int>(imported.partBounds.size() / 6),
                       imported.animatedTexcoords ? ", animated texture coordinates" : "", mesh::totalsLine());
}

void bundledMaterials(geom::BundledMeshTemplate& t)
{
    BundledTemplate& imported = t.m_import;
    if (imported.parts.empty())
        return;
    uint32_t standard = 0, additive = 0, failed = 0;
    imported.glows.clear();
    // The parts' geoms, in the material tree's order.
    std::vector<uint32_t> geomOf;
    for (size_t g = 0; g < t.m_materials.size(); ++g)
        for (size_t l = 0; l < t.m_materials[g].size(); ++l)
            geomOf.insert(geomOf.end(), t.m_materials[g][l].size(), static_cast<uint32_t>(g));
    for (size_t p = 0; p < imported.parts.size(); ++p)
    {
        BundledPart& part = imported.parts[p];
        if (!part.material)
            continue;
        translate(t, part);
        if (part.instance)
            ++standard;
        else if (part.material->m_state && part.material->m_state->m_alphaOne)
        {
            ++additive;
            // A glow: retail draws the lod-0 material only when that lod is drawn; the scene draws lod 0
            // with its levels (decision 10), so the lod-0 glows stand for the geom.
            if (p < geomOf.size() && part.bounds[0] <= part.bounds[3] &&
                p < geomFirstPart(t, geomOf[p]) + t.m_materials[geomOf[p]][0].size())
                addGlow(t, part, static_cast<uint32_t>(p), geomOf[p]);
        }
        else
            ++failed;
    }
    live().insert(&t);
    registerMesh(t);
    ++g_totals.templates;
    g_totals.standard += standard;
    g_totals.additive += additive;
    g_totals.failed += failed;
    ::renddx9abi::logf("BundledMesh import: %s -> %u standard, %u additive (%u glows), %u not made; totals %u "
                       "templates, %u, %u, %u",
                       t.m_name.c_str(), standard, additive, static_cast<unsigned int>(imported.glows.size()), failed,
                       g_totals.templates, g_totals.standard, g_totals.additive, g_totals.failed);
}

gfx::Texture bundledGlowTexture(const BundledTemplate& imported, const BundledGlow& glow)
{
    if (glow.part >= imported.parts.size() || !imported.parts[glow.part].material)
        return gfx::Texture();
    const geom::BundledMeshState* const state = imported.parts[glow.part].material->m_state;
    if (!state || state->m_textures.empty() || !state->m_textures[0])
        return gfx::Texture();
    return texture::of(state->m_textures[0]);
}

float bundledGlowLuminance()
{
    return scene::retailLux() / 3.14159265f;
}

uint32_t bundledVariant(const geom::BundledMeshTemplate& t, unsigned int geom, unsigned int lod, bool chosen)
{
    const BundledTemplate& imported = t.m_import;
    if (geom >= imported.firstVariant.size() || geom >= t.m_materials.size() || lod >= t.m_materials[geom].size())
        return ~0u;
    if (!chosen && geom < imported.generatedVariant.size() && imported.generatedVariant[geom] != ~0u)
        return imported.generatedVariant[geom];
    return imported.firstVariant[geom] + lod;
}

void bundledInstanceRelease(BundledInstance& instance)
{
    for (glare::SpriteId sprite : instance.glows)
        glare::remove(sprite);
    std::vector<glare::SpriteId>().swap(instance.glows);
    instance.glowGeom = ~0u;
    gpuscene::removeInstance(instance.id);
    instance.id = gpuscene::InstanceId();
    std::vector<const float*>().swap(instance.joints);
}

void bundledRelease(geom::BundledMeshTemplate& t)
{
    BundledTemplate& imported = t.m_import;
    gpuscene::removeMesh(imported.mesh);
    imported.mesh = gpuscene::MeshId();
    for (BundledPart& part : imported.parts)
        material::destroy(part.instance);
    // Freed, not only cleared: the template's storage is released without running its destructor.
    std::vector<BundledPart>().swap(imported.parts);
    std::vector<uint32_t>().swap(imported.firstVariant);
    std::vector<uint32_t>().swap(imported.generatedVariant);
    std::vector<std::vector<float>>().swap(imported.levelErrors);
    std::vector<float>().swap(imported.partBounds);
    std::vector<BundledGlow>().swap(imported.glows);
    std::vector<float>().swap(imported.positions);
    mesh::release(t.m_gpuGeometry);
    live().erase(&t);
}

void bundledRefresh()
{
    const uint32_t images = texture::images();
    if (images == g_imagesSeen)
        return;
    g_imagesSeen = images;
    uint32_t parts = 0;
    for (geom::BundledMeshTemplate* t : live())
        for (BundledPart& part : t->m_import.parts)
        {
            if (!part.material)
                continue;
            translate(*t, part);
            gpuscene::setMaterial(t->m_import.mesh, part.scenePart, part.instance);
            for (const BundledPart::Level& level : part.levels)
                gpuscene::setMaterial(t->m_import.mesh, level.scenePart, part.instance);
            ++parts;
        }
    static uint32_t refreshes = 0;
    if (parts && ++refreshes <= 4)
        logf("textures got images; %u bundled-mesh material instances rebuilt%s", parts,
             refreshes == 4 ? " (further ones are not logged)" : "");
}

} // namespace retail
} // namespace rendvk
