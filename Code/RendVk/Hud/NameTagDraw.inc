// rend-rewrite M6.3: the Vulkan draw half of the name tags. Included by
// Code/BF2/Geom/NameTagRendererDraw.inl inside its anonymous namespace in place of the D3D9 effect,
// state and draw calls (ntTechnique, ntSetValue, ntDrawQuad and the rest, there), so it sees
// NametagVertex. Not a translation unit of its own.
//
// Since M6.15 the name tags touch no D3D9 state and no effect. The draw functions keep their shipped
// bodies; what they give Nametag.fx's parameters is kept in a record here (nametagvk::Record), which
// like the effect keeps each value until it is set again. A draw runs the technique's vertex shader
// from Nametag.fx on the CPU over the vertices the draw would have read (the CPU buffers of
// NameTagBuffers.inc) and records the result through the 2D helper with the technique's pixel shader
// as a texture mode and the pass's state: alpha blending, no culling, no depth. Its textures are the
// renderer's textures the parameters were given; the icons and bars are file loads.

namespace nametagvk {

namespace draw2d = ::rendvk::draw2d;
namespace gfx = ::rendvk::gfx;

// One of Nametag.fx's float parameters: its name, floats per element and elements (1 for a value
// that is not an array), and its value, from the effect's initialiser where it has one.
struct FloatParameter
{
    const char* name;
    unsigned int columns;
    unsigned int elements;
    float* value;
};

// What the draw functions gave the effect, and the technique they set.
struct Record
{
    std::string technique;
    float fadeOut[2] = {};
    float crossFade = 0.0f;
    float colours[9 * 4] = {};
    float transformations[64 * 4] = {};
    float alphas[64] = {};
    float aspectMul[4] = {};
    float arrowMult[4] = {1.05f, 1.05f, 1.0f, 1.0f};  // fArrowMult, never set
    float arrowTrans[4] = {};
    float arrowRot[4] = {};
    float iconRot[4] = {};
    float iconOffset[2] = {};
    float flash[4] = {};
    float barTrans[4] = {};
    float healthValue = 0.0f;
    float aspectComp = 4.0f / 3.0f;                   // fAspectComp, never set
    int colour1 = 0;
    int colour2 = 0;
    const ::dice::hfe::dx9rend::EngineTexture* layer0 = nullptr;
    const ::dice::hfe::dx9rend::EngineTexture* layer1 = nullptr;
};
Record g_record;

FloatParameter* floatParameter(const char* name)
{
    Record& r = g_record;
    static FloatParameter table[] = {
        {"FadeOut", 2, 1, r.fadeOut},
        {"CrossFadeValue", 1, 1, &r.crossFade},
        {"ColorArray", 4, 9, r.colours},
        {"TransformationArray", 4, 64, r.transformations},
        {"AlphaArray", 1, 64, r.alphas},
        {"AspectMul", 4, 1, r.aspectMul},
        {"ArrowTransformation", 4, 1, r.arrowTrans},
        {"ArrowRotation", 4, 1, r.arrowRot},
        {"IconRotation", 4, 1, r.iconRot},
        {"IconTexOffset", 2, 1, r.iconOffset},
        {"IconFlashTexScaleOffset", 4, 1, r.flash},
        {"HealthBarTrans", 4, 1, r.barTrans},
        {"HealthValue", 1, 1, &r.healthValue},
    };
    for (FloatParameter& p : table)
        if (std::strcmp(p.name, name) == 0)
            return &p;
    return nullptr;
}

void logOnce(const char* what, const std::string& name)
{
    static std::set<std::string> logged;
    if (!logged.insert(std::string(what) + name).second)
        return;
    std::fprintf(stderr, "[rend-vk] NameTagRenderer: %s '%s' (logged once)\n", what, name.c_str());
    std::fflush(stderr);
}

// A parameter's value, as the effect takes it: `count` elements from the first (0: all of them),
// the rest kept; a texture parameter takes the renderer's texture.
void set(const char* name, const void* data, unsigned int count)
{
    if (std::strcmp(name, "TEXLAYER0") == 0 || std::strcmp(name, "TEXLAYER1") == 0)
    {
        const ::dice::hfe::dx9rend::EngineTexture* texture =
            static_cast<const ::dice::hfe::dx9rend::EngineTexture*>(data);
        (name[8] == '0' ? g_record.layer0 : g_record.layer1) = texture;
        return;
    }
    FloatParameter* p = floatParameter(name);
    if (!p)
    {
        logOnce("parameter not kept", name);
        return;
    }
    if (!data)
        return;
    const unsigned int elements = count && count < p->elements ? count : p->elements;
    std::memcpy(p->value, data, elements * p->columns * sizeof(float));
}

float saturate(float v)
{
    return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
}

// Element `index` of a constant array of `count` float4s; zeros out of range, as D3D9 reads
// constants past the array.
const float* element(const float* array, int index, int count)
{
    static const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    return index >= 0 && index < count ? array + 4 * index : zero;
}

void lerp4(const float* a, const float* b, float t, float* out)
{
    for (int i = 0; i < 4; ++i)
        out[i] = a[i] + (b[i] - a[i]) * t;
}

// 1 - saturate(w * fade.x + fade.y): the fade by the anchor's view-space w.
float fadeOut(float w, const float* fade)
{
    return 1.0f - saturate(w * fade[0] + fade[1]);
}

// Records `triangles` triangles of `vertexBuffer` (NametagVertex records) with the recorded
// technique: through the 16-bit `indexBuffer` from index 0 over `vertexCount` vertices, or without
// one from vertex 0.
void draw(void* vertexBuffer, void* indexBuffer, unsigned int triangles, unsigned int vertexCount)
{
    const Record& r = g_record;
    if (!triangles || !vertexBuffer)
        return;
    enum Kind { kName, kArrow, kBar, kIcon } kind;
    if (r.technique == "nametag")
        kind = kName;
    else if (r.technique == "nametag_arrow")
        kind = kArrow;
    else if (r.technique == "nametag_healthbar")
        kind = kBar;
    else if (r.technique == "nametag_vehicleIcons")
        kind = kIcon;
    else
    {
        logOnce("technique not drawn", r.technique);
        return;
    }

    // The vertices the draw reads, in triangle-list order.
    const unsigned int count = triangles * 3;
    const unsigned int span = indexBuffer ? vertexCount : count;
    const NtCpuBuffer* const vb = ntCpuBuffer(vertexBuffer);
    const NtCpuBuffer* const ib = indexBuffer ? ntCpuBuffer(indexBuffer) : nullptr;
    if (vb->data.count() < span || (ib && ib->data.count() < count))
    {
        logOnce("draw past its buffer", r.technique);
        return;
    }
    const NametagVertex* const in = static_cast<const NametagVertex*>(ntVertexLock(vertexBuffer, 0, span, 0));
    const unsigned short* const indices =
        ib ? static_cast<const unsigned short*>(ntIndexLock(indexBuffer, 0, count, 0)) : nullptr;
    static std::vector<draw2d::LayeredVertex> out;
    out.clear();
    {
        const float* const fade = r.fadeOut;
        const float crossFade = r.crossFade;
        const float* const colours = r.colours;
        const float* const transformations = r.transformations;
        const float* const alphas = r.alphas;
        const float* const aspectMul = r.aspectMul;
        const float* const arrowMult = r.arrowMult;
        const float* const arrowTrans = r.arrowTrans;
        const float* const arrowRot = r.arrowRot;
        const float* const barTrans = r.barTrans;
        const float* const iconRot = r.iconRot;
        const float* const iconOffset = r.iconOffset;
        const float* const flash = r.flash;
        const float aspectComp = r.aspectComp;
        const int colour1 = r.colour1, colour2 = r.colour2;
        out.resize(count);
        for (unsigned int i = 0; i < count; ++i)
        {
            const unsigned int index = indices ? indices[i] : i;
            draw2d::LayeredVertex& o = out[i];
            if (index >= span)
            {
                o = draw2d::LayeredVertex();
                continue;
            }
            const NametagVertex& v = in[index];
            float colour[4];
            o.u2 = o.v2 = 0.0f;
            switch (kind)
            {
            case kName:
            {
                // vsNametag: the slot's anchor plus the vertex, the colours cross-faded, the slot's
                // alpha faded by the anchor's w.
                const float* const t = element(transformations, v.slot, 64);
                o.x = v.x + t[0];
                o.y = v.y + t[1];
                o.z = v.z + t[2];
                lerp4(element(colours, v.colorIndex1, 9), element(colours, v.colorIndex2, 9),
                      crossFade, colour);
                colour[3] = (v.slot >= 0 && v.slot < 64 ? alphas[v.slot] : 0.0f) * fadeOut(t[3], fade);
                o.u = v.u;
                o.v = v.v;
                break;
            }
            case kArrow:
                // vsNametag_arrow: the vertex rotated and scaled by AspectMul, then moved to the
                // arrow's place; the first colour at half alpha.
                o.x = (v.x * arrowRot[0] + v.y * arrowRot[1]) * aspectMul[0] + arrowTrans[0] * arrowMult[0];
                o.y = (v.x * arrowRot[2] + v.y * arrowRot[3]) * aspectMul[1] + arrowTrans[1] * arrowMult[1];
                o.z = arrowTrans[2] * arrowMult[2];
                std::memcpy(colour, element(colours, v.colorIndex1, 9), sizeof(colour));
                colour[3] = 0.5f;
                o.u = v.u;
                o.v = v.v;
                break;
            case kBar:
            {
                // vsNametag_healthbar: the vertex at the bar's place; COLOR1 the cross-faded colours
                // (clamped, as a shader model 1 colour output is) times COLOR0's alpha, the fade.
                o.x = v.x + barTrans[0];
                o.y = v.y + barTrans[1];
                o.z = v.z + barTrans[2];
                lerp4(element(colours, colour1, 9), element(colours, colour2, 9), crossFade, colour);
                const float fadeAlpha = fadeOut(barTrans[3], fade);
                for (int c = 0; c < 4; ++c)
                    colour[c] = saturate(colour[c]) * fadeAlpha;
                o.u = o.u2 = v.u;
                o.v = o.v2 = v.v;
                break;
            }
            case kIcon:
            {
                // vsNametag_vehicleIcons: the vertex rotated in a square space (its y divided by
                // fAspectComp), moved to the icon's place; the icon's and the flash icon's texture
                // coordinates; the colours cross-faded, alpha faded.
                const float y = v.y / aspectComp;
                o.x = v.x * iconRot[0] + y * iconRot[2] + barTrans[0];
                o.y = (v.x * iconRot[1] + y * iconRot[3]) * aspectComp + barTrans[1];
                o.z = v.z + barTrans[2];
                lerp4(element(colours, colour1, 9), element(colours, colour2, 9), crossFade, colour);
                colour[3] *= fadeOut(barTrans[3], fade);
                o.u = v.u + iconOffset[0];
                o.v = v.v + iconOffset[1];
                o.u2 = v.u * flash[0] + flash[2];
                o.v2 = v.v * flash[1] + flash[3];
                break;
            }
            }
            o.colour = draw2d::packColour(colour[0], colour[1], colour[2], colour[3]);
        }
    }

    draw2d::Draw d;
    d.name = "nametag";
    d.topology = gfx::Topology::triangleList;
    d.layeredVertices = out.data();
    d.vertexCount = static_cast<uint32_t>(out.size());
    d.flags = draw2d::kVertexColour | draw2d::kTexture | draw2d::kDepth;
    d.blend = draw2d::alphaBlend();
    d.gpuTexture = ::rendvk::texture::of(r.layer0);
    // psNametag and psNametag_healthbar sample points, the arrow and the icons bilinearly; no mips,
    // clamped.
    const gfx::Filter filter = kind == kName || kind == kBar ? gfx::Filter::nearest : gfx::Filter::linear;
    d.sampler.magFilter = d.sampler.minFilter = filter;
    d.sampler.mipFilter = gfx::MipFilter::none;
    d.sampler.addressU = d.sampler.addressV = gfx::AddressMode::clamp;
    if (kind == kBar)
    {
        // psNametag_healthbar: the empty bar (TEXLAYER1) where HealthValue < u, else the full one.
        d.layer2 = draw2d::Layer2::threshold;
        d.layer2Mix = r.healthValue;
        d.gpuTexture2 = ::rendvk::texture::of(r.layer1);
    }
    else if (kind == kIcon)
    {
        // psNametag_icon: the icon and the flash icon (TEXLAYER1) mixed by CrossFadeValue.
        d.layer2 = draw2d::Layer2::lerp;
        d.layer2Mix = r.crossFade;
        d.gpuTexture2 = ::rendvk::texture::of(r.layer1);
    }
    draw2d::draw(d);
}

} // namespace nametagvk

// The seams NameTagRendererDraw.inl calls (its D3D9 build defines them over the effect and device).
inline void ntTechnique(dx9rend::Effect*, const char* name)
{
    nametagvk::g_record.technique = name;
}
inline void ntBegin(dx9rend::Effect*)
{
}
inline void ntBeginPass(dx9rend::Effect*, unsigned int)
{
}
inline void ntEnd(dx9rend::Effect*)
{
}
inline void ntSetValue(dx9rend::Effect*, const char* name, const void* data, unsigned int count)
{
    nametagvk::set(name, data, count);
}
inline void ntSetInt(dx9rend::Effect*, const char* name, int value)
{
    if (std::strcmp(name, "ColorIndex1") == 0)
        nametagvk::g_record.colour1 = value;
    else if (std::strcmp(name, "ColorIndex2") == 0)
        nametagvk::g_record.colour2 = value;
    else
        nametagvk::logOnce("parameter not kept", name);
}
inline void ntSetParam(dx9rend::ShaderParameter*, const char* name, const void* data, unsigned int count)
{
    nametagvk::set(name, data, count);
}
// The state manager's bracket: the draws set their own state.
inline void ntStatePush()
{
}
inline void ntStatePop()
{
}
inline void ntBindStream(void*, unsigned int)
{
}
inline void ntBindIndices(void*)
{
}
inline void ntDrawQuad(dx9rend::Effect*, void* vertexBuffer)
{
    nametagvk::draw(vertexBuffer, 0, 2, 6);
}
inline void ntDrawIndexed(dx9rend::Effect*, void* vertexBuffer, void* indexBuffer, unsigned int triangles,
                          unsigned int vertexCount)
{
    nametagvk::draw(vertexBuffer, indexBuffer, triangles, vertexCount);
}
