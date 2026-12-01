// rend-rewrite M3.12: the retail import of skinned meshes; see SkinnedMesh.h. Built into the
// renderer image, where the template types live.
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/Geom/SkinnedMeshTemplate.h"
#include "../../BF2/RendDX9/Texture.h"

#include "SkinnedMesh.h"

#include "ObjectNormals.h"
#include "../Lod/Lod.h"
#include "../Material/Standard.h"
#include "../Mesh/Mesh.h"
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

// The geometry's layout (Mesh/Mesh.h): position, normal, tangent, texture coordinates, two joints
// and their weights.
constexpr uint32_t kStride = 44;

// A joint index that names no joint: the vertex follows the instance's transform.
constexpr uint8_t kNoJoint = 0xFF;

// Alpha-tested techniques (`alpha_test` in the name) test at 127 of 255 and draw both faces, as
// retail's finalizeMaterials sets them for its alpha materials (alphaTestRef 127, no culling).
constexpr float kAlphaRef = 127.0f / 255.0f;

// Roughness and specular occlusion by the colour texture's and the template's paths (decision 11
// as amended). Vanilla's skinned textures are one atlas per soldier kit, head, flag or prop, so the
// classes are coarse; metalness is 0 and retail's gloss (the normal map's alpha) is not read. The
// specular occlusion is below 1 for fabric, whose fibres hide much of its reflection. Tuned by eye.
struct SurfaceClass
{
    const char* pattern;
    float roughness;
    float specularOcclusion;
};
const SurfaceClass kClasses[] = {
    {"head", 0.5f, 0.8f},      {"flag", 0.85f, 0.4f},     {"cloth", 0.85f, 0.4f}, {"parachute", 0.8f, 0.5f},
    {"antenna", 0.6f, 0.8f},   {"oil_pump", 0.6f, 0.8f},
};
const SurfaceClass kDefaultClass = {"", 0.7f, 0.5f};  // soldier kits: mostly fabric

std::string lower(const char* s)
{
    std::string out(s ? s : "");
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out;
}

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

std::set<geom::SkinnedMeshTemplate*>& live()
{
    static std::set<geom::SkinnedMeshTemplate*> s;
    return s;
}

uint32_t g_imagesSeen = 0;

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

// The material's normal map: texture 1, by its name a tangent-space map (`_b`) or an object-space
// one (`_b_os`). readMaterials leaves it unloaded at the lower shader qualities. A texture's name is
// its path with `.dds` until a deferred load renames it to its cache key, the path lowercased
// without the extension (TextureManager::reupload, texture::attach), so both forms are read.
struct NormalSource
{
    const dx9rend::EngineTexture* texture = nullptr;
    bool objectSpace = false;
};

bool endsWith(const std::string& s, const char* suffix)
{
    const size_t n = std::strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

NormalSource normalSource(const geom::SkinnedMeshMaterial& m)
{
    NormalSource n;
    if (m.textures.size() < 2 || !m.textures[1])
        return n;
    std::string name = lower(m.textures[1]->name.c_str());
    if (endsWith(name, ".dds"))
        name.resize(name.size() - 4);
    if (endsWith(name, "_b_os"))
    {
        n.texture = m.textures[1];
        n.objectSpace = true;
    }
    else if (endsWith(name, "_b"))
        n.texture = m.textures[1];
    return n;
}

// The bake mesh of part `p`'s triangles: every part with the same normal map is converted together,
// so the map is converted once over all of its triangles.
normals::Mesh bakeMesh(const geom::SkinnedMeshTemplate& t, const dx9rend::EngineTexture* map,
                       std::vector<lod::Range>& ranges)
{
    const SkinnedTemplate& imported = t.m_import;
    ranges.clear();
    for (const SkinnedPart& part : imported.parts)
    {
        if (!part.material || part.normalMap != map)
            continue;
        lod::Range r;
        r.firstIndex = part.firstIndex;
        r.indexCount = part.indexCount;
        r.vertexOffset = part.vertexOffset;
        ranges.push_back(r);
    }
    normals::Mesh m;
    m.normals = imported.normals.data();
    m.tangents = imported.tangents.data();
    m.texcoords = imported.texcoords.data();
    m.vertexCount = static_cast<uint32_t>(imported.normals.size() / 3);
    m.indices = imported.indices.data();
    m.indexCount = static_cast<uint32_t>(imported.indices.size());
    m.ranges = ranges.data();
    m.rangeCount = static_cast<uint32_t>(ranges.size());
    m.name = t.m_name.c_str();
    for (const SkinnedPart& part : imported.parts)
        if (part.normalMap == map)
            m.map = part.normalMapPath.c_str();
    return m;
}

material::standard::Desc standardDesc(const geom::SkinnedMeshTemplate& t, const SkinnedPart& part)
{
    const geom::SkinnedMeshMaterial& m = *part.material;
    material::standard::Desc d;
    d.name = t.m_name.c_str();
    if (!m.textures.empty() && m.textures[0])
        d.baseColour = texture::of(m.textures[0]);
    if (part.normalMap && part.objectSpaceNormal)
    {
        if (!t.m_import.normals.empty())
        {
            std::vector<lod::Range> ranges;
            d.normal = normals::tangentSpace(part.normalMap, bakeMesh(t, part.normalMap, ranges), &t);
        }
    }
    else if (part.normalMap)
        d.normal = texture::of(part.normalMap);
    d.roughness[0] = d.roughness[1] = part.roughness;
    d.specularOcclusion[0] = d.specularOcclusion[1] = part.specularOcclusion;
    d.metalness = 0.0f;
    const std::map<uint32_t, std::string>::const_iterator technique =
        t.m_import.techniques.find(techniqueKey(part.geom, part.lod, part.index));
    if (technique != t.m_import.techniques.end() && technique->second.find("alpha_test") != std::string::npos)
    {
        d.state.alpha = material::AlphaMode::cutout;
        d.state.twoSided = true;
        d.alphaCutoff = kAlphaRef;
    }
    return d;
}

struct Totals
{
    uint32_t templates = 0;
    uint32_t standard = 0;
    uint32_t converted = 0;  // materials with an object-space normal map
    uint32_t failed = 0;
};
Totals g_totals;

void translate(const geom::SkinnedMeshTemplate& t, SkinnedPart& part)
{
    const material::standard::Desc d = standardDesc(t, part);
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

// Registers the template as a scene mesh, as the bundled import does: its parts in tree order, each
// lod one variant with the lod's bounds, and a geom with generated levels one more variant.
void registerMesh(geom::SkinnedMeshTemplate& t)
{
    SkinnedTemplate& imported = t.m_import;
    gpuscene::removeMesh(imported.mesh);
    imported.mesh = gpuscene::MeshId();
    imported.firstVariant.clear();
    imported.generatedVariant.clear();
    std::vector<gpuscene::Part> parts;
    std::vector<gpuscene::Variant> variants;
    std::vector<gpuscene::Level> levels;
    size_t next = 0;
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
                SkinnedPart& it = imported.parts[next];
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
                SkinnedPart& it = imported.parts[p];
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

// Generates each geom's levels from its lod 0 (bind-pose positions), appending them to `lists`.
// Materials share no vertices, so each is simplified on its own as a bundled part is.
void generateLevels(geom::SkinnedMeshTemplate& t, const uint16_t* indices, uint32_t count, std::vector<uint16_t>& lists)
{
    SkinnedTemplate& imported = t.m_import;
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
                    SkinnedPart::Level pl;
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

// True if some material's normal map is an object-space one, so the conversion needs the vertices.
bool needsConversion(const geom::SkinnedMeshTemplate& t)
{
    for (const auto& lods : t.m_materials)
        for (const auto& materials : lods)
            for (const geom::SkinnedMeshMaterial& m : materials)
                if (normalSource(m).objectSpace)
                    return true;
    return false;
}

} // namespace

void skinnedTechnique(geom::SkinnedMeshTemplate& t, uint32_t geom, uint32_t lod, uint32_t material, const char* name)
{
    t.m_import.techniques[techniqueKey(geom, lod, material)] = name ? name : "";
}

void skinnedVertices(geom::SkinnedMeshTemplate& t, const SkinnedFileLayout& layout)
{
    SkinnedTemplate& imported = t.m_import;
    mesh::Geometry& gpu = t.m_gpuGeometry;
    mesh::release(gpu);
    imported.positions.clear();
    imported.normals.clear();
    imported.tangents.clear();
    imported.texcoords.clear();
    imported.joints.clear();
    const uint32_t count = t.m_vertexCount;
    const uint32_t stride = t.m_vertexStride;
    const unsigned char* const source = static_cast<const unsigned char*>(t.m_vertexData);
    if (!source || !count)
        return;
    const auto fits = [stride](int offset, uint32_t bytes) { return offset >= 0 && uint32_t(offset) + bytes <= stride; };
    if (!fits(layout.position, 12) || !fits(layout.normal, 12) || !fits(layout.blendWeight, 4) ||
        !fits(layout.blendIndices, 4) || !fits(layout.texcoord0, 8))
    {
        mesh::logNotLoaded(t.m_name.c_str(), "a vertex layout without position, normal, blend weight, blend indices "
                                             "or texture coordinates");
        return;
    }
    const bool tangents = fits(layout.tangent, 12);

    // Each lod's joint list, and for each vertex the first joint of its material's palette and the
    // palette's size; vertices no material names follow the instance's transform.
    std::vector<uint32_t> base(count, ~0u), paletteSize(count, 0);
    std::vector<uint32_t> jointGeom(count, 0), jointLod(count, 0);
    uint32_t tooMany = 0;
    imported.joints.resize(t.m_materials.size());
    for (size_t g = 0; g < t.m_materials.size(); ++g)
    {
        imported.joints[g].resize(t.m_materials[g].size());
        for (size_t l = 0; l < t.m_materials[g].size(); ++l)
        {
            if (g >= t.m_geoms.size() || l >= t.m_geoms[g].lods.size())
                continue;
            const geom::SkinnedMeshLod& lod = t.m_geoms[g].lods[l];
            const uint32_t palettes = std::min<uint32_t>(lod.paletteCount, 4u);
            std::vector<SkinnedJoint>& joints = imported.joints[g][l];
            std::vector<uint32_t> first(palettes, 0);
            for (uint32_t p = 0; p < palettes; ++p)
            {
                first[p] = static_cast<uint32_t>(joints.size());
                for (size_t e = 0; e < lod.parts[p].size(); ++e)
                {
                    SkinnedJoint j;
                    j.palette = static_cast<uint8_t>(p);
                    j.entry = static_cast<uint8_t>(std::min<size_t>(e, 255));
                    joints.push_back(j);
                }
            }
            if (joints.size() >= kNoJoint)
            {
                ++tooMany;
                joints.clear();
                continue;
            }
            for (size_t m = 0; m < t.m_materials[g][l].size(); ++m)
            {
                const geom::SkinnedMeshMaterial& material = t.m_materials[g][l][m];
                if (m >= palettes)
                    continue;  // retail reads a palette it never filled; the vertices follow the transform
                const uint32_t end = std::min<uint32_t>(material.vertexStart + material.vertexCount, count);
                for (uint32_t v = material.vertexStart; v < end; ++v)
                {
                    base[v] = first[m];
                    paletteSize[v] = static_cast<uint32_t>(lod.parts[m].size());
                    jointGeom[v] = static_cast<uint32_t>(g);
                    jointLod[v] = static_cast<uint32_t>(l);
                }
            }
        }
    }
    if (tooMany)
        logf("%s: %u lods have more than 254 joints; their vertices follow the transform", t.m_name.c_str(), tooMany);

    const bool convert = needsConversion(t);
    std::vector<unsigned char> out(size_t(count) * kStride, 0);
    imported.positions.resize(size_t(count) * 3);
    if (convert)
    {
        imported.normals.resize(size_t(count) * 3);
        imported.tangents.resize(size_t(count) * 4);
        imported.texcoords.resize(size_t(count) * 2);
    }
    uint32_t outside = 0;
    for (uint32_t v = 0; v < count; ++v)
    {
        const unsigned char* const in = source + size_t(v) * stride;
        unsigned char* const o = &out[size_t(v) * kStride];
        float position[3], normal[3], tangent[3] = {0.0f, 0.0f, 0.0f}, uv[2], weight;
        std::memcpy(position, in + layout.position, sizeof(position));
        std::memcpy(normal, in + layout.normal, sizeof(normal));
        std::memcpy(uv, in + layout.texcoord0, sizeof(uv));
        std::memcpy(&weight, in + layout.blendWeight, sizeof(weight));
        if (tangents)
            std::memcpy(tangent, in + layout.tangent, sizeof(tangent));
        const unsigned char* const blend = in + layout.blendIndices;
        // The bitangent: retail's shader builds it as cross(tangent, normal) * (1 - 2 flip), with the
        // flip in the blend indices' third byte (RaShaderSM.fx, getBinormalFlipping), so the native
        // sign is 2 flip - 1, as for bundled meshes.
        const float sign = blend[2] ? 1.0f : -1.0f;

        std::memcpy(o, position, sizeof(position));
        short* const n = reinterpret_cast<short*>(o + 12);
        n[0] = snorm16(normal[0]);
        n[1] = snorm16(normal[1]);
        n[2] = snorm16(normal[2]);
        n[3] = 0;
        short* const tg = reinterpret_cast<short*>(o + 20);
        tg[0] = snorm16(tangent[0]);
        tg[1] = snorm16(tangent[1]);
        tg[2] = snorm16(tangent[2]);
        tg[3] = sign > 0.0f ? 32767 : -32767;
        std::memcpy(o + 28, uv, sizeof(uv));

        // Two joints: the palette indices remapped into the lod's list, blended by the weight and
        // one minus it (RaShaderSM.fx, getBlendWeight).
        weight = weight < 0.0f ? 0.0f : weight > 1.0f ? 1.0f : weight;
        const float weights[2] = {weight, 1.0f - weight};
        for (int k = 0; k < 2; ++k)
        {
            uint8_t joint = kNoJoint;
            if (base[v] != ~0u)
            {
                if (blend[k] < paletteSize[v])
                {
                    joint = static_cast<uint8_t>(base[v] + blend[k]);
                    if (weights[k] > 0.0f)
                    {
                        float* const b = imported.joints[jointGeom[v]][jointLod[v]][joint].bounds;
                        for (int i = 0; i < 3; ++i)
                        {
                            b[i] = std::min(b[i], position[i]);
                            b[3 + i] = std::max(b[3 + i], position[i]);
                        }
                    }
                }
                else if (weights[k] > 0.0f)
                    ++outside;
            }
            o[36 + k] = joint;
        }
        const unsigned char w0 = static_cast<unsigned char>(std::floor(weight * 255.0f + 0.5f));
        o[40] = w0;
        o[41] = static_cast<unsigned char>(255 - w0);

        std::memcpy(&imported.positions[size_t(v) * 3], position, sizeof(position));
        if (convert)
        {
            std::memcpy(&imported.normals[size_t(v) * 3], normal, sizeof(normal));
            std::memcpy(&imported.tangents[size_t(v) * 4], tangent, sizeof(tangent));
            imported.tangents[size_t(v) * 4 + 3] = sign;
            std::memcpy(&imported.texcoords[size_t(v) * 2], uv, sizeof(uv));
        }
    }
    if (outside)
        logf("%s: %u vertex weights name a palette entry past their palette; they follow the transform",
             t.m_name.c_str(), outside);

    mesh::Stream& stream = gpu.streams[0];
    stream = mesh::Stream();
    stream.add(mesh::Usage::position, 0, gfx::VertexElement::float3, 0);
    stream.add(mesh::Usage::normal, 0, gfx::VertexElement::short4n, 12);
    if (tangents)
        stream.add(mesh::Usage::tangent, 0, gfx::VertexElement::short4n, 20);
    stream.add(mesh::Usage::texcoord, 0, gfx::VertexElement::float2, 28);
    stream.add(mesh::Usage::joints, 0, gfx::VertexElement::ubyte4, 36);
    stream.add(mesh::Usage::jointWeights, 0, gfx::VertexElement::ubyte4n, 40);
    uint64_t size = 0;
    mesh::place(stream, size, count, kStride);
    gpu.vertices = mesh::upload(out.data(), size, t.m_name.c_str());
    gpu.vertexCount = gpu.vertices ? count : 0;
    if (!gpu.vertices)
        stream = mesh::Stream();
}

void skinnedIndices(geom::SkinnedMeshTemplate& t, const uint16_t* indices, uint32_t count)
{
    SkinnedTemplate& imported = t.m_import;
    mesh::Geometry& gpu = t.m_gpuGeometry;
    for (SkinnedPart& part : imported.parts)
        material::destroy(part.instance);
    imported.parts.clear();
    const bool lists = t.m_primitiveType == 4u;
    for (size_t g = 0; g < t.m_materials.size(); ++g)
        for (size_t l = 0; l < t.m_materials[g].size(); ++l)
            for (size_t m = 0; m < t.m_materials[g][l].size(); ++m)
            {
                const geom::SkinnedMeshMaterial& material = t.m_materials[g][l][m];
                SkinnedPart part;
                part.material = &material;
                part.geom = static_cast<uint32_t>(g);
                part.lod = static_cast<uint32_t>(l);
                part.index = static_cast<uint32_t>(m);
                const NormalSource normal = normalSource(material);
                part.normalMap = normal.texture;
                part.objectSpaceNormal = normal.objectSpace;
                if (normal.texture)
                    part.normalMapPath = normal.texture->name;
                const SurfaceClass& surface = surfaceClass(!material.textures.empty() && material.textures[0]
                                                               ? material.textures[0]->name.c_str()
                                                               : nullptr,
                                                           t.m_path.c_str());
                part.roughness = surface.roughness;
                part.specularOcclusion = surface.specularOcclusion;
                part.vertexOffset = static_cast<int32_t>(material.vertexStart);
                part.firstIndex = material.indexStart;
                part.indexCount = lists ? material.primitiveCount * 3u : 0u;
                if (part.firstIndex + part.indexCount > count)
                    part.indexCount = 0;
                imported.parts.push_back(part);
            }
    if (!lists)
        logf("%s: not a triangle list (primitive type %u); not drawn", t.m_name.c_str(), t.m_primitiveType);

    std::vector<uint16_t> uploadList;
    generateLevels(t, indices, count, uploadList);
    std::vector<float>().swap(imported.positions);
    if (!imported.normals.empty())
        imported.indices.assign(indices, indices + count);
    const uint16_t* const upload = uploadList.empty() ? indices : uploadList.data();
    const uint32_t uploadCount = uploadList.empty() ? count : static_cast<uint32_t>(uploadList.size());
    if (gpu.vertices && uploadCount)
    {
        gpu.indices = mesh::upload(upload, 2ull * uploadCount, t.m_name.c_str());
        gpu.indexCount = gpu.indices ? uploadCount : 0;
    }
    if (gpu.indices)
        mesh::countLoad(gpu.vertices.size, gpu.indices.size);
    uint32_t joints = 0;
    for (const auto& lods : imported.joints)
        for (const auto& list : lods)
            joints = std::max<uint32_t>(joints, static_cast<uint32_t>(list.size()));
    ::renddx9abi::logf("SkinnedMesh: %s -> %u vertices (%llu bytes), %u indices (%llu bytes), up to %u joints a lod; %s",
                       t.m_name.c_str(), gpu.vertexCount, static_cast<unsigned long long>(gpu.vertices.size),
                       gpu.indexCount, static_cast<unsigned long long>(gpu.indices.size), joints, mesh::totalsLine());
}

void skinnedMaterials(geom::SkinnedMeshTemplate& t)
{
    SkinnedTemplate& imported = t.m_import;
    if (imported.parts.empty())
        return;
    uint32_t standard = 0, converted = 0, failed = 0;
    for (SkinnedPart& part : imported.parts)
    {
        translate(t, part);
        if (part.instance)
            ++standard;
        else
            ++failed;
        if (part.objectSpaceNormal)
            ++converted;
    }
    live().insert(&t);
    registerMesh(t);
    ++g_totals.templates;
    g_totals.standard += standard;
    g_totals.converted += converted;
    g_totals.failed += failed;
    ::renddx9abi::logf("SkinnedMesh import: %s -> %u standard (%u with an object-space normal map), %u not made; "
                       "totals %u templates, %u, %u, %u",
                       t.m_name.c_str(), standard, converted, failed, g_totals.templates, g_totals.standard,
                       g_totals.converted, g_totals.failed);
}

uint32_t skinnedVariant(const geom::SkinnedMeshTemplate& t, unsigned int geom, unsigned int lod, bool chosen)
{
    const SkinnedTemplate& imported = t.m_import;
    if (geom >= imported.firstVariant.size() || geom >= t.m_materials.size() || lod >= t.m_materials[geom].size())
        return ~0u;
    if (!chosen && geom < imported.generatedVariant.size() && imported.generatedVariant[geom] != ~0u)
        return imported.generatedVariant[geom];
    return imported.firstVariant[geom] + lod;
}

void skinnedInstanceRelease(SkinnedInstance& instance)
{
    gpuscene::removeInstance(instance.id);
    instance.id = gpuscene::InstanceId();
    std::vector<float>().swap(instance.matrices);
    std::vector<const float*>().swap(instance.joints);
}

void skinnedRelease(geom::SkinnedMeshTemplate& t)
{
    SkinnedTemplate& imported = t.m_import;
    gpuscene::removeMesh(imported.mesh);
    imported.mesh = gpuscene::MeshId();
    for (SkinnedPart& part : imported.parts)
        material::destroy(part.instance);
    normals::release(&t);
    // Freed, not only cleared: the template's storage is released without running its destructor.
    std::vector<SkinnedPart>().swap(imported.parts);
    std::vector<uint32_t>().swap(imported.firstVariant);
    std::vector<uint32_t>().swap(imported.generatedVariant);
    std::vector<std::vector<float>>().swap(imported.levelErrors);
    std::vector<std::vector<std::vector<SkinnedJoint>>>().swap(imported.joints);
    std::map<uint32_t, std::string>().swap(imported.techniques);
    std::vector<float>().swap(imported.positions);
    std::vector<float>().swap(imported.normals);
    std::vector<float>().swap(imported.tangents);
    std::vector<float>().swap(imported.texcoords);
    std::vector<uint16_t>().swap(imported.indices);
    mesh::release(t.m_gpuGeometry);
    live().erase(&t);
}

void skinnedRefresh()
{
    const bool converted = normals::poll();
    const uint32_t images = texture::images();
    if (images == g_imagesSeen && !converted)
        return;
    g_imagesSeen = images;
    uint32_t parts = 0;
    for (geom::SkinnedMeshTemplate* t : live())
        for (SkinnedPart& part : t->m_import.parts)
        {
            translate(*t, part);
            gpuscene::setMaterial(t->m_import.mesh, part.scenePart, part.instance);
            for (const SkinnedPart::Level& level : part.levels)
                gpuscene::setMaterial(t->m_import.mesh, level.scenePart, part.instance);
            ++parts;
        }
    static uint32_t refreshes = 0;
    if (parts && ++refreshes <= 4)
        logf("textures got images or normal maps were converted; %u skinned-mesh material instances rebuilt%s", parts,
             refreshes == 4 ? " (further ones are not logged)" : "");
}

} // namespace retail
} // namespace rendvk
