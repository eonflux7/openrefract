// rend-rewrite M6.3: the Vulkan draw of the name tags. Included by
// Code/BF2/Geom/NameTagRendererDraw.inl, whose ntDraw calls nametagvk::draw in place of the
// renderer's draw, so it sees NametagVertex and the unit's buffer and effect seams. Not a
// translation unit of its own.
//
// The draw functions keep their shipped bodies: the technique, the parameters they set, the effect's
// Begin and pass (blending, no culling, no depth). The draw reads the technique and its parameters
// back from the effect, as the menu's 2D halves do, runs the technique's vertex shader from
// Nametag.fx on the CPU over the vertices the draw would have read (through read-only locks), and
// records the result through the 2D helper with the technique's pixel shader as a texture mode. Its
// textures are the renderer's textures the parameters were given (texture::effectTexture): the icons
// and bars are file loads, which have no D3D9 texture the effect could hold.

namespace nametagvk {

namespace draw2d = ::rendvk::draw2d;
namespace gfx = ::rendvk::gfx;

// Nametag.fx's parameters, read back from the effect.
struct Parameters
{
    ID3DXEffect* fx;

    explicit Parameters(ID3DXEffect* effect) : fx(effect) {}

    D3DXHANDLE bySemantic(const char* semantic) const { return fx->GetParameterBySemantic(nullptr, semantic); }

    // `count` floats of the parameter with semantic `semantic` (or, without one, name `name`); zeros
    // if the effect has no such parameter.
    void floats(const char* semantic, float* out, unsigned int count, const char* name = nullptr) const
    {
        std::memset(out, 0, count * sizeof(float));
        const D3DXHANDLE h = semantic ? bySemantic(semantic) : fx->GetParameterByName(nullptr, name);
        if (h)
            fx->GetFloatArray(h, out, count);
    }

    int integer(const char* semantic) const
    {
        INT value = 0;
        if (const D3DXHANDLE h = bySemantic(semantic))
            fx->GetInt(h, &value);
        return value;
    }

    // The GPU texture of the texture parameter with semantic `semantic`.
    gfx::Texture texture(const char* semantic) const
    {
        return ::rendvk::texture::of(::rendvk::texture::effectTexture(fx, bySemantic(semantic)));
    }
};

// The current technique's name; empty without one.
std::string techniqueName(ID3DXEffect* fx)
{
    D3DXHANDLE technique = fx->GetCurrentTechnique();
    D3DXTECHNIQUE_DESC desc;
    if (!technique || FAILED(fx->GetTechniqueDesc(technique, &desc)) || !desc.Name)
        return std::string();
    return desc.Name;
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

void logSkipped(const std::string& technique)
{
    static std::set<std::string> logged;
    if (!logged.insert(technique).second)
        return;
    std::fprintf(stderr, "[rend-vk] NameTagRenderer: technique '%s' is not drawn (logged once)\n",
                 technique.c_str());
    std::fflush(stderr);
}

// Records `triangles` triangles of `vertexBuffer` (NametagVertex records) with the current technique
// of `effect`: through the 16-bit `indexBuffer` from index 0 over `vertexCount` vertices, or without
// one from vertex 0.
void draw(void* effect, void* vertexBuffer, void* indexBuffer, unsigned int triangles,
          unsigned int vertexCount)
{
    using namespace ::dice::hfe::dx9rend;
    ID3DXEffect* const fx = static_cast<ID3DXEffect*>(effectD3dxHandle(effect));
    if (!fx || !triangles)
        return;
    const std::string technique = techniqueName(fx);
    const Parameters p(fx);
    enum Kind { kName, kArrow, kBar, kIcon } kind;
    if (technique == "nametag")
        kind = kName;
    else if (technique == "nametag_arrow")
        kind = kArrow;
    else if (technique == "nametag_healthbar")
        kind = kBar;
    else if (technique == "nametag_vehicleIcons")
        kind = kIcon;
    else
    {
        logSkipped(technique);
        return;
    }

    // The vertices the draw reads, in triangle-list order.
    const unsigned int count = triangles * 3;
    const unsigned int span = indexBuffer ? vertexCount : count;
    const NametagVertex* const in =
        static_cast<const NametagVertex*>(vertexBufferLock(vertexBuffer, 0, span, 0x10 /* READONLY */));
    const unsigned short* const indices =
        indexBuffer ? static_cast<const unsigned short*>(
                          indexBufferLock(indexBuffer, 0, count, 0x10 /* READONLY */))
                    : nullptr;
    static std::vector<draw2d::LayeredVertex> out;
    out.clear();
    if (in && (!indexBuffer || indices))
    {
        float fade[2], crossFade;
        float colours[9 * 4];
        p.floats("FadeOut", fade, 2);
        p.floats("CrossFadeValue", &crossFade, 1);
        p.floats("ColorArray", colours, 9 * 4);
        static float transformations[64 * 4], alphas[64];
        float aspectMul[4], arrowMult[4], arrowTrans[4], arrowRot[4], barTrans[4], iconRot[4];
        float iconOffset[2], flash[4], aspectComp;
        int colour1 = 0, colour2 = 0;
        switch (kind)
        {
        case kName:
            p.floats("TransformationArray", transformations, 64 * 4);
            p.floats("AlphaArray", alphas, 64);
            break;
        case kArrow:
            p.floats("AspectMul", aspectMul, 4);
            p.floats(nullptr, arrowMult, 4, "fArrowMult");
            p.floats("ArrowTransformation", arrowTrans, 4);
            p.floats("ArrowRotation", arrowRot, 4);
            break;
        case kBar:
        case kIcon:
            p.floats("HealthBarTrans", barTrans, 4);
            colour1 = p.integer("ColorIndex1");
            colour2 = p.integer("ColorIndex2");
            if (kind == kIcon)
            {
                p.floats("IconRotation", iconRot, 4);
                p.floats("IconTexOffset", iconOffset, 2);
                p.floats("IconFlashTexScaleOffset", flash, 4);
                p.floats(nullptr, &aspectComp, 1, "fAspectComp");
            }
            break;
        }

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
    if (indices)
        indexBufferUnlock(indexBuffer);
    if (in)
        vertexBufferUnlock(vertexBuffer);
    if (out.empty())
        return;

    draw2d::Draw d;
    d.topology = gfx::Topology::triangleList;
    d.layeredVertices = out.data();
    d.vertexCount = static_cast<uint32_t>(out.size());
    d.flags = draw2d::kVertexColour | draw2d::kTexture | draw2d::kDepth;
    d.gpuTexture = p.texture("TEXLAYER0");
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
        p.floats("HealthValue", &d.layer2Mix, 1);
        d.gpuTexture2 = p.texture("TEXLAYER1");
    }
    else if (kind == kIcon)
    {
        // psNametag_icon: the icon and the flash icon (TEXLAYER1) mixed by CrossFadeValue.
        d.layer2 = draw2d::Layer2::lerp;
        p.floats("CrossFadeValue", &d.layer2Mix, 1);
        d.gpuTexture2 = p.texture("TEXLAYER1");
    }
    // As the renderer's draw wrappers do before the device draw: issue the state manager's deferred
    // states (the pass's render states) so the helper sees them.
    stateManagerPreDrawApply();
    draw2d::draw(d);
}

} // namespace nametagvk
