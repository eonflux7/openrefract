// rend-rewrite M5.10: the particles' adapter (Particles.h). Built into the renderer image, where the
// particle templates live. Retail layer (README, Rules).
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"
#include "../../BF2/Core/Ids.h"
#include "../../BF2/Game/Objects/Fx/IEffectController.h"
#include "../../BF2/Game/Objects/IObject.h"
#include "../../BF2/Geom/BundledMeshTemplate.h"
#include "../../BF2/Geom/GeometryTemplateManager.h"
#include "../../BF2/Geom/IGeometryTemplate.h"
#include "../../BF2/Geom/ParticleSystem/ParticleRawLayout.h"
#include "../../BF2/Geom/ParticleSystem/ParticleSystemManager.h"
#include "../../BF2/Math/Mat4.h"
#include "../../BF2/Physics/HeightmapCluster.h"

#include "Particles.h"

#include "../D3D9Off/Bridge.h"
#include "../GpuScene/GpuScene.h"
#include "../Particle/Particle.h"
#include "../Scene/Scene.h"
#include "../Texture/Texture.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace dice {
namespace hfe {

extern IBase* g_GeometryTemplateManager;

namespace geom {

// ParticleSystemManager.cpp: the template registry by name (the emitter template's child).
IParticleSystemTemplate* particleSystemManagerFindTemplateByName(const char* name);

namespace {

namespace pt = ::rendvk::particle;

constexpr float kPi = 3.14159265f;
constexpr float kDegrees = 180.0f / kPi;

// Retail's emitter types (ParticleSystemTemplates.cpp, SpriteParticleEmitterTypeNames) and the raw
// field each descriptor type keeps it in (no getter exists).
enum RetailShape
{
    kStandard = 0,         // within an ellipsoid of the emit radius
    kRadialDirection = 1,  // a ring about the emit radius's longest axis, leaving outward
    kRadial = 2,           // the same ring, leaving along the emit direction
    kBox = 3,              // within the three emit ranges
};

void logOnce(const char* what)
{
    static std::vector<std::string> said;
    if (std::find(said.begin(), said.end(), what) != said.end())
        return;
    said.push_back(what);
    std::fprintf(stderr, "[rend-vk] particles: %s (logged once)\n", what);
    std::fflush(stderr);
}

// A retail graph's value at life share t: the cubic a t^3 + b t^2 + c t + d (Particles.fx).
float cubic(const Vec4& g, float t)
{
    return ((g.x * t + g.y) * t + g.z) * t + g.w;
}

// A curve of keys sampled from a graph, clamped to [low, 1] as retail clamps it.
void sampleGraph(pt::Curve& c, const Vec4& g, float low)
{
    c.count = pt::Curve::kMaxKeys;
    for (uint32_t k = 0; k < c.count; ++k)
    {
        const float t = float(k) / float(c.count - 1);
        c.age[k] = t;
        c.value[k] = std::min(std::max(cubic(g, t), low), 1.0f);
    }
}

bool constantGraph(const Vec4& g)
{
    return g.x == 0.0f && g.y == 0.0f && g.z == 0.0f;
}

// A retail display colour as linear: a gamma of 2.2 up to 1, and linear above it, where retail's
// overbright colours are multipliers. [CHOSEN] by eye.
float linear(float c)
{
    c = std::max(c, 0.0f);
    return c <= 1.0f ? std::pow(c, 2.2f) : c;
}

// The range a retail distribution draws from (Core/Random.h): its value; a uniform from value to
// variation; an exponential to three times its mean; a normal to two deviations. `symmetric`: a
// random sign makes it symmetric about 0.
void distributionRange(const RandomDistribution& d, float& low, float& high, bool& symmetric)
{
    switch (d.distribution)
    {
    case CRD_UNIFORM: low = std::min(d.value, d.variation); high = std::max(d.value, d.variation); break;
    case CRD_EXPONENTIAL: low = 0.0f; high = 3.0f * d.value; break;
    case CRD_NORMAL: low = d.value - 2.0f * d.variation; high = d.value + 2.0f * d.variation; break;
    default: low = high = d.distribution == CRD_NONE ? d.value : 0.0f; break;
    }
    symmetric = d.relative;
}

float distributionReach(const RandomDistribution& d)
{
    float low, high;
    bool symmetric;
    distributionRange(d, low, high, symmetric);
    return std::max(std::fabs(low), std::fabs(high));
}

// Row-vector affine product: a then b.
void mul(const float* a, const float* b, float* out)
{
    float r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r[i * 4 + j] = a[i * 4 + 0] * b[0 * 4 + j] + a[i * 4 + 1] * b[1 * 4 + j] + a[i * 4 + 2] * b[2 * 4 + j] +
                           a[i * 4 + 3] * b[3 * 4 + j];
    std::memcpy(out, r, sizeof(r));
}

const float kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

// ------------------------------------------------------------------------------- conversion

// A template converted: the native emitter and what the adapter keeps of the template for its
// instances.
struct Converted
{
    bool tried = false;
    int type = -1;
    pt::EmitterId emitter;
    // The native ring's axis turned onto retail's (a ring about x or z); identity otherwise.
    float basis[16];
    float delay = 0.0f;
    float duration = 0.0f;  // 0: until stopped
    bool looping = false;
    bool forceToWater = false;
    float waterOffset = 0.0f;
    int quality = 0;
    // A system that emits systems: its carriers' settings and its child template.
    struct Carriers
    {
        IParticleSystemTemplate* child = nullptr;
        float rate = 0.0f;
        float prewarm = 0.0f;
        float life[2] = {0.0f, 0.0f};
        float speed[2] = {0.0f, 0.0f};
        float direction[3] = {0.0f, 1.0f, 0.0f};
        float coneCos = 1.0f;
        float radius[3] = {0.0f, 0.0f, 0.0f};
        float gravity = 0.0f;
        float drag = 0.0f;
        Vec4 gravityGraph = {0, 0, 0, 1};
        Vec4 dragGraph = {0, 0, 0, 1};
        Vec4 speedGraph = {0, 0, 0, 1};
        bool collide = false;
        float bounce = 0.0f;
        float slide = 1.0f;
        float inherit = 0.0f;  // the share of the carrier's velocity its child's particles take
    } carriers;
};

struct MeshParticleMesh
{
    BundledMeshTemplate* bundled = nullptr;  // registered under kMeshPrefix + the name
    std::string name;
};

const char kMeshPrefix[] = "rendvk.meshparticle.";

struct State;
State& state();

// The cone about the emit direction from retail's random angles about x, y and z (degrees): the
// largest angle about an axis across the direction.
float coneOf(const Vec3& direction, const Vec3& angles)
{
    const float d[3] = {direction.x, direction.y, direction.z};
    const float a[3] = {std::fabs(angles.x), std::fabs(angles.y), std::fabs(angles.z)};
    float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (length <= 0.0f)
        length = 1.0f;
    float cone = 0.0f;
    for (int i = 0; i < 3; ++i)
        if (std::fabs(d[i]) / length < 0.9f)
            cone = std::max(cone, a[i]);
    return std::min(cone, 180.0f);
}

int retailShapeOf(IParticleSystemTemplate* t, int type)
{
    switch (type)
    {
    case 0: return psmDescriptor0<int>(t, 0x264);
    case 1: return psmDescriptor1<int>(t, 0x214);
    case 2: return psmDescriptor2<int>(t, 0x224);
    case 3: return psmDescriptor3<int>(t, 0x188);
    case 4: return psmDescriptor4<int>(t, 0x258);
    }
    return kStandard;
}

// The shape, its direction and the basis that turns a ring onto retail's axis.
void convertShape(IParticleSystemTemplate* t, int type, pt::Desc& d, Converted& c)
{
    std::memcpy(c.basis, kIdentity, sizeof(c.basis));
    const Vec3 radius = t->getEmitRadius();
    const Vec3 direction = t->getEmitDirection();
    float dir[3] = {direction.x, direction.y, direction.z};
    const int shape = retailShapeOf(t, type);
    if (shape == kStandard)
    {
        if (radius.x > 0.0f || radius.y > 0.0f || radius.z > 0.0f)
        {
            d.shape = pt::Shape::sphere;
            d.extent[0] = radius.x;
            d.extent[1] = radius.y;
            d.extent[2] = radius.z;
        }
    }
    else if (shape == kBox)
    {
        d.shape = pt::Shape::box;
        d.extent[0] = distributionReach(t->getEmitRangeX());
        d.extent[1] = distributionReach(t->getEmitRangeY());
        d.extent[2] = distributionReach(t->getEmitRangeZ());
    }
    else
    {
        // The ring's axis is the emit radius's longest (the first on a tie); its radius comes from
        // the two ranges across it, its height from the range along it.
        int axis = 0;
        if (radius.y > radius.x)
            axis = 1;
        if (radius.z > (axis == 1 ? radius.y : radius.x))
            axis = 2;
        const RandomDistribution* ranges[3] = {&t->getEmitRangeX(), &t->getEmitRangeY(), &t->getEmitRangeZ()};
        float inner = 1e9f, outer = 0.0f;
        for (int i = 0; i < 3; ++i)
            if (i != axis)
            {
                float low, high;
                bool symmetric;
                distributionRange(*ranges[i], low, high, symmetric);
                inner = std::min(inner, std::min(std::fabs(low), std::fabs(high)));
                outer = std::max(outer, std::max(std::fabs(low), std::fabs(high)));
            }
        d.shape = pt::Shape::disc;
        d.extent[0] = outer;
        d.extent[1] = distributionReach(*ranges[axis]);
        d.innerRadius = std::min(inner, outer);
        d.arc = std::min(2.0f * std::fabs(t->getRandomRadialDirection()), 360.0f);
        d.outward = shape == kRadialDirection;
        // A ring about x or z: the native ring is about y, turned onto retail's axis by the
        // instance's basis, and the emit direction turned back.
        if (axis != 1 && type != 4)
        {
            static const float aboutX[16] = {0, 1, 0, 0, 1, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1};
            static const float aboutZ[16] = {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1};
            const float* r = axis == 0 ? aboutX : aboutZ;
            std::memcpy(c.basis, r, sizeof(c.basis));
            // The native direction n with n R = dir: n = dir R^T.
            const float n[3] = {dir[0] * r[0] + dir[1] * r[1] + dir[2] * r[2],
                                dir[0] * r[4] + dir[1] * r[5] + dir[2] * r[6],
                                dir[0] * r[8] + dir[1] * r[9] + dir[2] * r[10]};
            std::memcpy(dir, n, sizeof(dir));
        }
    }
    std::memcpy(d.direction, dir, sizeof(dir));
    d.coneAngle = coneOf(direction, t->getRandomDirectionAngle());
}

// What every type shares: spawning, ranges of life and speed, forces, collision.
void convertCommon(IParticleSystemTemplate* t, int type, pt::Desc& d, Converted& c)
{
    c.type = type;
    c.delay = std::max(t->getEmitDelay(), 0.0f);
    c.duration = std::max(t->getEmitTime(), 0.0f);
    c.looping = t->getIsLooping() && c.duration > 0.0f;
    c.forceToWater = t->getForceToWaterSurface();
    c.waterOffset = t->getWaterSurfaceOffset();
    c.quality = t->getQualityLevel();

    d.rate = std::max(t->getEmitFrequency(), 0.0f);
    d.delay = c.delay;
    d.duration = c.duration;
    d.prewarm = std::max(t->getPreWarmTime(), 0.0f);
    const float life = std::max(t->getTimeToLive(), 0.0f);
    d.lifetime[0] = life;
    d.lifetime[1] = life + std::max(t->getRandomTimeToLive(), 0.0f);
    const float speed = t->getEmitSpeed(), random = std::fabs(t->getRandomSpeed());
    d.speed[0] = std::max(speed - random, 0.0f);
    d.speed[1] = std::max(speed + random, 0.0f);
    // The emit speed graph runs over the emission time; with none, its value at its start.
    const Vec4& speedGraph = t->getEmitSpeedGraph();
    if (!constantGraph(speedGraph) && c.duration > 0.0f)
        sampleGraph(d.speedOverDuration, speedGraph, 0.0f);
    else
    {
        const float scale = std::min(std::max(cubic(speedGraph, 0.0f), 0.0f), 1.0f);
        d.speed[0] *= scale;
        d.speed[1] *= scale;
    }
    convertShape(t, type, d, c);
    // The engine hands the owner's velocity over (setVelocity); the particles take all of it.
    d.inherit = 1.0f;

    d.gravity[1] = t->getGravity();
    if (!constantGraph(t->getGravityGraph()) || t->getGravityGraph().w != 1.0f)
        sampleGraph(d.gravityCurve, t->getGravityGraph(), 0.0f);
    d.quadraticDrag = std::max(t->getAirResistance(), 0.0f);
    if (!constantGraph(t->getAirResistanceGraph()) || t->getAirResistanceGraph().w != 1.0f)
        sampleGraph(d.dragCurve, t->getAirResistanceGraph(), 0.0f);
    d.wind = std::max(t->getWindAffectionFactor(), 0.0f);

    d.localSpace = t->getIsLocalSystem();
    if (t->getCollisionEnable())
    {
        d.collision = pt::Collision::bounce;
        d.bounce = std::min(std::max(t->getCollisionSpeedAlongNormal(), 0.0f), 1.0f);
        d.friction = std::min(std::max(1.0f - t->getCollisionSpeedAlongPlane(), 0.0f), 1.0f);
        d.radius = 0.0f;
    }
    if (c.forceToWater)
    {
        d.holdToPlane = true;
        d.collidePlane = false;
    }
}

// What the sprite-like types share (sprites, meshes, trails, non-screen-aligned): size, colour,
// opacity and light. Retail's size is half the quad's side; `meshScale` keeps it a mesh's scale.
void convertSprite(IParticleSpriteSystemTemplate* t, pt::Desc& d, bool additive, bool meshScale)
{
    const float size = std::max(t->getParticleMaxSize(), 0.0f), random = std::fabs(t->getRandomSize());
    const float side = meshScale ? 1.0f : 2.0f;
    d.size[0] = side * std::max(size - random, 0.1f * size);
    d.size[1] = side * (size + random);
    sampleGraph(d.sizeCurve, t->getSizeGraph(), 0.0f);
    sampleGraph(d.opacityCurve, t->getTransparencyGraph(), 0.0f);

    // The colour: colour 1 blended to colour 2 over the life, as linear multipliers; the random
    // intensity retail adds becomes a range of brightness about it.
    const Vec3 c1 = t->getColor1(), c2 = t->getColor2();
    const Vec4& blend = t->getColorBlendGraph();
    pt::ColourCurve& cc = d.colourCurve;
    cc.count = pt::ColourCurve::kMaxKeys;
    float mean = 0.0f;
    for (uint32_t k = 0; k < cc.count; ++k)
    {
        const float a = float(k) / float(cc.count - 1);
        const float b = std::min(std::max(cubic(blend, a), 0.0f), 1.0f);
        cc.age[k] = a;
        cc.value[k][0] = linear(c1.x + (c2.x - c1.x) * b);
        cc.value[k][1] = linear(c1.y + (c2.y - c1.y) * b);
        cc.value[k][2] = linear(c1.z + (c2.z - c1.z) * b);
        mean += (c1.x + c2.x + c1.y + c2.y + c1.z + c2.z) / 6.0f;
    }
    mean = std::max(mean / float(cc.count), 0.1f);
    const float spread = std::min(std::fabs(t->getRandomIntensity()) / mean, 0.9f);
    for (int i = 0; i < 3; ++i)
    {
        d.colourA[i] = 1.0f - spread;
        d.colourB[i] = 1.0f + spread;
    }

    // Light: retail's light factor blends the unlit colour into the lit one; an additive system is
    // unlit. The unlit part shines as a sunlit white surface would (the retail light scale).
    float lit = t->getLightAffectionFactor();
    if (lit < 0.0f)
        lit = 1.0f;  // the template's default: lit
    if (additive)
        lit = 0.0f;
    lit = std::min(lit, 1.0f);
    d.lit = lit;
    d.emission = (1.0f - lit) * ::rendvk::scene::retailLux() / kPi;
    d.additive = additive ? 1.0f : 0.0f;
    d.volume = 0.5f;
    d.softness = additive ? 0.3f : 0.5f;
}

// The texture and its frames: retail's relative frame size gives the grid; the frames play at the
// animation speed (or once over the life) from a random frame.
template <typename T>
void convertFrames(T* t, pt::Desc& d, dx9rend::EngineTexture* texture, bool hasPlayOnce, bool playOnce)
{
    d.texture = ::rendvk::texture::of(texture);
    if (texture && !d.texture)
        logOnce("a particle template's texture has no GPU image; it draws as a soft disc");
    if (!t->getAnimationEnable())
        return;
    const unsigned int count = t->getAnimationFrameCount();
    if (count <= 1)
        return;
    const float w = t->getAnimationFrameWidthRelative(), h = t->getAnimationFrameHeightRelative();
    unsigned int columns = w > 0.0f ? unsigned(std::lround(1.0f / w)) : t->getAnimationFrameCountX();
    columns = std::max(columns, 1u);
    unsigned int rows = h > 0.0f ? unsigned(std::lround(1.0f / h)) : (count + columns - 1) / columns;
    rows = std::max(rows, 1u);
    d.frameColumns = columns;
    d.frameRows = rows;
    d.frameCount = std::min(count, columns * rows);
    if (hasPlayOnce && playOnce)
        d.framesOverLife = true;
    else
        d.framesPerSecond = std::max(t->getAnimationSpeed(), 0.0f);
}

// A sprite's rotation and spin (radians and radians per second in retail): a random rotation of
// pi or more is any rotation; a random spin spreads the spin both ways about 0.
void convertSpin(float randomRotation, float spin, float randomSpin, const Vec4& graph, pt::Desc& d)
{
    if (std::fabs(randomRotation) >= kPi)
    {
        d.rotation[0] = 0.0f;
        d.rotation[1] = 360.0f;
    }
    else
    {
        d.rotation[0] = -std::fabs(randomRotation) * kDegrees;
        d.rotation[1] = std::fabs(randomRotation) * kDegrees;
    }
    const float base = spin * kDegrees, wide = std::fabs(randomSpin) * kDegrees;
    if (wide > 0.0f)
    {
        d.spin[0] = -(std::fabs(base) + wide);
        d.spin[1] = std::fabs(base) + wide;
    }
    else
        d.spin[0] = d.spin[1] = base;
    sampleGraph(d.spinCurve, graph, 0.0f);
}

// The mesh particle geometry as a bundled template the GPU scene knows, loaded once per name.
MeshParticleMesh* meshParticleMesh(const std::string& name);

std::string nameOf(IParticleSystemTemplate* t)
{
    return ::renddx9abi::fromHostString(t->getName());
}

void convert(IParticleSystemTemplate* t, Converted& c)
{
    c.tried = true;
    const int type = t->getSystemType();
    const std::string name = nameOf(t);
    pt::Desc d;
    d.name = name.c_str();
    convertCommon(t, type, d, c);
    switch (type)
    {
    case 0:
    {
        IParticleSystemTemplateType0* const s = static_cast<IParticleSystemTemplateType0*>(t);
        const bool additive = s->getParticleTypeRef() == 2;  // Sorted, PointSprite, Additive
        convertSprite(s, d, additive, false);
        convertFrames(s, d, psmDescriptor0<dx9rend::EngineTexture*>(t, 0x25C), true, s->getAnimationPlayOnce());
        convertSpin(s->getRandomRotation(), s->getRotationSpeed(), s->getRandomRotationSpeed(), t->getRotationGraph(), d);
        const Vec2 pivot = s->getPivotOffset();
        d.pivot[0] = 0.5f * pivot.x;
        d.pivot[1] = 0.5f * pivot.y;
        if (t->getAlignRotationToSpeed())
        {
            d.draw = pt::Draw::velocity;
            d.rotation[0] = d.rotation[1] = 0.0f;
            d.spin[0] = d.spin[1] = 0.0f;
        }
        break;
    }
    case 4:
    {
        IParticleSystemTemplateType4* const s = static_cast<IParticleSystemTemplateType4*>(t);
        convertSprite(s, d, false, false);
        convertFrames(s, d, psmDescriptor4<dx9rend::EngineTexture*>(t, 0x250), true, s->getAnimationPlayOnce());
        convertSpin(s->getRandomRotation(), s->getRotationSpeed(), s->getRandomRotationSpeed(), t->getRotationGraph(), d);
        const Vec2 pivot = s->getPivotOffset();
        d.pivot[0] = 0.5f * pivot.x;
        d.pivot[1] = 0.5f * pivot.y;
        d.draw = pt::Draw::oriented;
        d.softness = 0.1f;
        break;
    }
    case 2:
    {
        IParticleSystemTemplateType2* const s = static_cast<IParticleSystemTemplateType2*>(t);
        convertSprite(s, d, false, false);
        convertFrames(s, d, psmDescriptor2<dx9rend::EngineTexture*>(t, 0x21C), false, false);
        // The trail fades in at its head and out at its tail over shares of the life.
        const float in = std::max(s->getFadeInFactor(), 0.0f), out = std::max(s->getFadeOutFactor(), 0.0f);
        for (uint32_t k = 0; k < d.opacityCurve.count; ++k)
        {
            const float a = d.opacityCurve.age[k];
            float ramp = 1.0f;
            if (in > 0.0f)
                ramp = std::min(ramp, a / in);
            if (out > 0.0f)
                ramp = std::min(ramp, (1.0f - a) / out);
            d.opacityCurve.value[k] *= std::min(std::max(ramp, 0.0f), 1.0f);
        }
        d.draw = pt::Draw::ribbon;
        d.volume = 0.3f;
        break;
    }
    case 1:
    {
        IParticleSystemTemplateType1* const s = static_cast<IParticleSystemTemplateType1*>(t);
        const bool additive = s->getBlendMode() == 1;  // AlphaBlend, Additive
        convertSprite(s, d, additive, true);
        const Vec3 rs = s->getRotationSpeed(), rrs = s->getRandomRotationSpeed();
        const float spin = std::sqrt(rs.x * rs.x + rs.y * rs.y + rs.z * rs.z);
        const float wide = std::sqrt(rrs.x * rrs.x + rrs.y * rrs.y + rrs.z * rrs.z);
        d.spin[0] = spin;
        d.spin[1] = spin + wide;
        d.rotation[0] = 0.0f;
        d.rotation[1] = 360.0f;
        const std::string geometry = ::renddx9abi::fromHostString(s->getGeometry());
        MeshParticleMesh* const m = meshParticleMesh(geometry);
        const ::rendvk::retail::BundledTemplate* const import = m && m->bundled ? &m->bundled->m_import : nullptr;
        if (additive)
        {
            // Additive meshes are sparks (mp_spark: a thin tube, its texture fading from head to
            // tail): untextured streaks along their motion, as wide and long as the mesh's bounds
            // across and along at the particle's scale, at least 1.5 pixels wide. [CHOSEN] the
            // stretch: retail lengthens the mesh by its directional scale, here a hundredth of a
            // second of motion per unit of it.
            float extent[3] = {0.0f, 0.0f, 0.0f};
            if (import)
                for (size_t i = 0; i + 5 < import->partBounds.size(); i += 6)
                {
                    const float* b = &import->partBounds[i];
                    for (int a = 0; a < 3; ++a)
                        if (b[a] <= b[a + 3])
                            extent[a] = std::max(extent[a], b[a + 3] - b[a]);
                }
            std::sort(extent, extent + 3);
            const float width = extent[1] > 0.0f ? extent[1] : 0.05f;
            d.draw = pt::Draw::velocity;
            d.size[0] *= width;
            d.size[1] *= width;
            d.aspect = extent[2] > width ? extent[2] / width : 1.0f;
            d.stretch = 0.01f * std::max(s->getDirectionalScale(), 0.0f);
            d.minPixels = 1.5f;
            d.softness = 0.0f;
            d.spin[0] = d.spin[1] = 0.0f;
            break;
        }
        if (!import || !::rendvk::gpuscene::alive(import->mesh) || import->generatedVariant.empty())
        {
            std::fprintf(stderr, "[rend-vk] particles: %s: mesh %s has no GPU-scene mesh; not drawn\n", name.c_str(),
                         geometry.c_str());
            return;
        }
        d.draw = pt::Draw::mesh;
        d.mesh = import->mesh;
        d.variant = import->generatedVariant[0] != ~0u ? import->generatedVariant[0] : import->firstVariant[0];
        // Its radius: the farthest corner of its parts' bounds.
        float radius = 0.0f;
        for (size_t i = 0; i + 5 < import->partBounds.size(); i += 6)
        {
            const float* b = &import->partBounds[i];
            if (b[0] > b[3])
                continue;
            float r = 0.0f;
            for (int a = 0; a < 3; ++a)
                r += std::max(b[a] * b[a], b[a + 3] * b[a + 3]);
            radius = std::max(radius, std::sqrt(r));
        }
        d.meshRadius = radius > 0.0f ? radius : 1.0f;
        break;
    }
    case 3:
    {
        // Carriers on the CPU (decision 19): the child template moves with each.
        IParticleSystemEmitterTemplate* const s = static_cast<IParticleSystemEmitterTemplate*>(t);
        const std::string childName = ::renddx9abi::fromHostString(s->getParticleSystemTemplate());
        Converted::Carriers& k = c.carriers;
        k.child = particleSystemManagerFindTemplateByName(childName.c_str());
        if (!k.child)
            std::fprintf(stderr, "[rend-vk] particles: %s: child system %s not found\n", name.c_str(), childName.c_str());
        k.rate = d.rate;
        k.prewarm = d.prewarm;
        k.life[0] = d.lifetime[0];
        k.life[1] = d.lifetime[1];
        k.speed[0] = t->getEmitSpeed() - std::fabs(t->getRandomSpeed());
        k.speed[1] = t->getEmitSpeed() + std::fabs(t->getRandomSpeed());
        k.speed[0] = std::max(k.speed[0], 0.0f);
        std::memcpy(k.direction, d.direction, sizeof(k.direction));
        k.coneCos = std::cos(d.coneAngle / kDegrees);
        const Vec3 radius = t->getEmitRadius();
        k.radius[0] = radius.x;
        k.radius[1] = radius.y;
        k.radius[2] = radius.z;
        k.gravity = t->getGravity();
        k.drag = d.quadraticDrag;
        k.gravityGraph = t->getGravityGraph();
        k.dragGraph = t->getAirResistanceGraph();
        k.speedGraph = t->getEmitSpeedGraph();
        k.collide = t->getCollisionEnable();
        k.bounce = d.bounce;
        k.slide = 1.0f - d.friction;
        k.inherit = std::max(s->getSpeedFromParticle(), 0.0f);
        return;
    }
    default:
        std::fprintf(stderr, "[rend-vk] particles: %s: unknown system type %d; not drawn\n", name.c_str(), type);
        return;
    }
    c.emitter = pt::addEmitter(d);
}

// ------------------------------------------------------------------------------- instances

class ParticleInstance;

struct State
{
    std::unordered_map<IParticleSystemTemplate*, Converted> converted;
    std::unordered_map<std::string, MeshParticleMesh> meshes;
    ParticleSystemInstanceList instances;    // what the engine created and has not removed
    std::vector<ParticleInstance*> removed;  // removed, waiting for their particles
    std::vector<ParticleInstance*> doomed;   // destroyed at the next update
    unsigned int quality = 2;
    bool paused = false;
};

State& state()
{
    static State s;
    return s;
}

MeshParticleMesh* meshParticleMesh(const std::string& name)
{
    State& s = state();
    auto found = s.meshes.find(name);
    if (found != s.meshes.end())
        return &found->second;
    MeshParticleMesh& m = s.meshes[name];
    m.name = name;
    IGeometryTemplateManager* const manager =
        static_cast<IGeometryTemplateManager*>(static_cast<void*>(g_GeometryTemplateManager));
    IGeometryTemplate* const source = manager ? manager->getTemplate(::renddx9abi::makeHostString(name)) : nullptr;
    if (!source)
        return &m;
    // The same file as a bundled template, which the bundled import brings into the GPU scene; the
    // manager's active template is left as it was.
    IGeometryTemplate* const active = manager->getActive();
    IGeometryTemplate* const bundled =
        manager->createTemplate(CID_BundledMeshTemplate, ::renddx9abi::makeHostString(kMeshPrefix + name));
    manager->setActive(active);
    if (!bundled || bundled->getClassId() != CID_BundledMeshTemplate)
        return &m;
    // Registered under the prefixed key, it loads the file of the source's name from its folder.
    bundled->setName(source->getName());
    bundled->setPath(source->getPath());
    if (!bundled->isLoaded())
        bundled->load();
    m.bundled = static_cast<BundledMeshTemplate*>(bundled);
    return &m;
}

Converted& convertedOf(IParticleSystemTemplate* t)
{
    Converted& c = state().converted[t];
    if (!c.tried)
        convert(t, c);
    return c;
}

// The water level at a point, or none.
bool waterLevel(const float* at, float& level)
{
    IBase* const found = ::dice::hfe::classManager->getSingleton(::renddx9abi::HostString("HeightmapCluster"));
    if (!found)
        return false;
    world::IHeightmapCluster* const cluster = static_cast<world::IHeightmapCluster*>(static_cast<void*>(found));
    level = cluster->getWaterLevelInWorldCoords(at[0], at[2]);
    return true;
}

// One carrier of a system that emits systems: moved here, owning a native instance of the child.
struct Carrier
{
    float position[3];
    float velocity[3];
    float age = 0.0f;
    float life = 0.0f;
    pt::InstanceId child;
};

class ParticleInstance : public IParticleSystemInstance
{
public:
    // BF2.exe's EffectBundle writes the FOV override byte at +0x08 (setFovOverride): the first
    // byte after the vtable pointer on x64.
    unsigned char m_fovOverride = 0;

    explicit ParticleInstance(IParticleSystemTemplate* t) : m_template(t)
    {
        static_assert(sizeof(void*) == 8, "the FOV override byte sits right after the vtable pointer");
        std::memcpy(m_local, kIdentity, sizeof(m_local));
        std::memcpy(m_world, kIdentity, sizeof(m_world));
        m_gasRadius = t->getMinGasCloudRadius();
    }

    ~ParticleInstance() override
    {
        dropNative();
    }

    // ---- the engine's slots (Geom/ParticleSystem/ParticleSystemManager.h)
    int reserved01() const override { return m_template->getSystemType(); }
    void reserved02() const override
    {
        ParticleInstance* self = const_cast<ParticleInstance*>(this);
        self->m_emitting = false;
        self->dropNative();
        self->m_gasAge = 0.0f;
    }
    void reserved03(bool firstPerson) override { start(firstPerson); }
    void reserved04() override { stop(); }
    bool reserved05() const override { return m_emitting; }
    void setPaused(bool paused) override { m_paused = paused; }
    bool reserved07() const override { return m_paused; }
    void reserved08() override
    {
        m_detached = true;
        m_controller = nullptr;
        m_owner = nullptr;
        m_parent = nullptr;
    }
    void reserved09(bool value) override { m_visible = value; }
    bool reserved10() const override { return m_visible; }
    void reserved11(intptr_t value) override { m_owner = reinterpret_cast<world::IObject*>(value); }
    intptr_t reserved12() const override { return reinterpret_cast<intptr_t>(m_owner); }
    void reserved13(intptr_t value) override { m_parent = reinterpret_cast<const Mat4*>(value); }
    void* reserved14(const void* value) override
    {
        std::memcpy(m_local, value, sizeof(m_local));
        return m_local;
    }
    const void* reserved15() const override { return m_local; }
    void reserved16(const Vec3& value) override { m_speedDirection = value; }
    const Vec3& reserved17() const override { return m_speedDirection; }
    void reserved18(const void* value) override
    {
        const float* p = static_cast<const float*>(value);
        float n[3] = {p[0], p[1], p[2]};
        const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (length > 0.0f)
            for (float& v : n)
                v /= length;
        m_plane.normal[0] = n[0];
        m_plane.normal[1] = n[1];
        m_plane.normal[2] = n[2];
        m_plane.offset = p[3];
        m_hasPlane = true;
    }
    void reserved19(float value) override { m_speed = value; }
    float reserved20() const override { return m_speed; }
    void reserved21(int, int) override {}
    void reserved22(float value) override { m_alpha = value; }
    float reserved23() const override { return m_alpha; }
    void reserved24(float value) override { m_emitScale = value; }
    float reserved25() const override { return m_emitScale; }
    void reserved26(float value) override { m_emitSpeedScale = value; }
    float reserved27() const override { return m_emitSpeedScale; }
    void reserved28(const Vec3& value) override { m_directionScale = value; }
    const Vec3& reserved29() const override { return m_directionScale; }
    void reserved30(float value) override { m_ageScale = value; }
    float reserved31() const override { return m_ageScale; }
    void reserved32(float value) override
    {
        if (value != 0.0f)
            logOnce("a start age (EffectBundle::setStartAgeForAllEffects) is not converted");
        m_startAge = value;
    }
    float reserved33() const override { return m_startAge; }
    int reserved34() const override { return 0; }
    IParticleSystemTemplate* getTemplate() const override { return m_template; }
    void reserved36(const Vec3& value) override { m_extraVelocity = value; }
    void reserved37() override { logOnce("a single spawn (particle instance +0x94) is not converted"); }
    float reserved38() const override
    {
        // A rough reach of its particles: the largest size and the distance at its top speed.
        return m_template->getEmitSpeed() * m_template->getTimeToLive() + 2.0f;
    }
    int reserved39() const override { return alive() ? 1 : 0; }
    const Vec3& getPosition() const override { return m_position; }
    void reserved41(float value) override { update(value); }
    void reserved42(bool firstPerson) override
    {
        if (!m_active || m_firstPerson == firstPerson || reserved01() == 2)
            return;
        m_firstPerson = firstPerson;
        pt::setLayer(m_native, firstPerson ? pt::Layer::overlay : pt::Layer::world);
        for (Carrier& k : m_carriers)
            pt::setLayer(k.child, firstPerson ? pt::Layer::overlay : pt::Layer::world);
    }
    float getGasCloudRadius() const override { return m_gasRadius; }
    void setPlayer(void* value) override { m_player = value; }
    void* getPlayer() const override { return m_player; }
    void setMaterial(int value) override { m_materialId = value; }
    int getMaterial() const override { return m_materialId; }
    void setEffectController(world::IEffectController* value) override
    {
        m_controller = value;
        m_owner = value ? value->getObject() : nullptr;
    }
    world::IEffectController* getEffectController() const override { return m_controller; }
    bool getWaterSide() const override { return false; }

    // ---- the adapter's

    // Alive: spawning, or particles (or carriers) left.
    bool alive() const
    {
        if (m_emitting)
            return true;
        if (pt::alive(m_native) && !pt::finished(m_native))
            return true;
        for (const Carrier& k : m_carriers)
            if (k.age < k.life || (pt::alive(k.child) && !pt::finished(k.child)))
                return true;
        return false;
    }

    // The frame's update: placement, scales, carriers, the gas cloud and the emitting state.
    void update(float seconds)
    {
        const float scale = m_paused ? 0.0f : std::max(m_ageScale, 0.0f);
        const float dt = seconds * scale;
        place();
        if (m_active && m_template->getGasCloudType())
        {
            float time = m_template->getGasCloudRadiusTime();
            if (time == 0.0f)
                time = 1.0f;
            m_gasAge = std::min(m_gasAge + dt, time);
            const float share = m_gasAge / time;
            m_gasRadius = m_template->getMinGasCloudRadius() * (1.0f - share) + m_template->getMaxGasCloudRadius() * share;
        }
        if (m_emitting)
        {
            m_clock += dt;
            const Converted& c = *m_converted;
            if (c.duration > 0.0f && m_clock >= c.delay + c.duration)
            {
                if (c.looping)
                    restart();
                else
                    m_emitting = false;
            }
        }
        if (pt::alive(m_native))
        {
            pt::setTransform(m_native, m_world);
            pt::setTimeScale(m_native, scale);
            pt::setOpacity(m_native, m_alpha);
            pt::setSpawnScale(m_native, m_emitScale);
            pt::setSpeedScale(m_native, m_emitSpeedScale);
            const float v[3] = {m_speed * m_speedDirection.x + m_extraVelocity.x,
                                m_speed * m_speedDirection.y + m_extraVelocity.y,
                                m_speed * m_speedDirection.z + m_extraVelocity.z};
            pt::setVelocity(m_native, v);
            placePlane(m_native, m_world + 12);
        }
        if (m_converted && m_converted->type == 3)
            moveCarriers(dt, seconds);
    }

    void stop()
    {
        m_emitting = false;
        pt::stop(m_native);
    }

    // Removed by the engine: it stops, leaves its owner and goes once nothing is left.
    void leave()
    {
        if (m_active && m_controller)
            m_controller->decNumEmittersPlaying();
        m_active = false;
        reserved08();
        stop();
    }

    // Finished: the effect controller's count of emitters playing drops, as retail's update did.
    void deactivate()
    {
        if (!m_active)
            return;
        m_active = false;
        if (m_controller)
            m_controller->decNumEmittersPlaying();
    }

    bool active() const { return m_active; }

    void dropNative()
    {
        pt::remove(m_native);
        m_native = pt::InstanceId();
        for (Carrier& k : m_carriers)
            pt::remove(k.child);
        m_carriers.clear();
    }

private:
    void start(bool firstPerson)
    {
        State& s = state();
        m_converted = &convertedOf(m_template);
        if (m_converted->quality > int(s.quality))
            return;
        if (!m_active)
        {
            m_active = true;
            if (m_controller)
                m_controller->addNumEmittersPlaying();
        }
        m_firstPerson = firstPerson && reserved01() != 2;
        m_emitting = true;
        m_clock = 0.0f;
        place();
        restart();
    }

    // A fresh native instance (or carriers' clock); the last one lives out its particles.
    void restart()
    {
        const Converted& c = *m_converted;
        m_clock = 0.0f;
        m_spawnCarry = 0.0;
        m_prewarmed = false;
        if (pt::alive(m_native))
            pt::release(m_native);
        m_native = pt::InstanceId();
        if (c.type == 3 || !pt::alive(c.emitter))
            return;
        pt::InstanceDesc d;
        d.emitter = c.emitter;
        d.transform = m_world;
        d.layer = m_firstPerson ? pt::Layer::overlay : pt::Layer::world;
        d.opacity = m_alpha;
        d.spawnScale = m_emitScale;
        d.speedScale = m_emitSpeedScale;
        d.timeScale = m_paused ? 0.0f : m_ageScale;
        m_native = pt::addInstance(d);
        placePlane(m_native, m_world + 12);
    }

    // Its world transform: the native ring's basis and the engine's direction scale, then its local
    // transform, then its owner's visual transform (or the parent matrix). A detached one stays put.
    void place()
    {
        if (m_detached)
            return;
        float local[16];
        std::memcpy(local, m_local, sizeof(local));
        if (m_converted)
            mul(m_converted->basis, local, local);
        if (m_directionScale.x != 1.0f || m_directionScale.y != 1.0f || m_directionScale.z != 1.0f)
        {
            float scale[16] = {m_directionScale.x, 0, 0, 0, 0, m_directionScale.y, 0, 0, 0, 0, m_directionScale.z, 0,
                               0, 0, 0, 1};
            mul(scale, local, local);
        }
        if (m_owner)
            mul(local, m_owner->getVisualAbsoluteTransformation().m, m_world);
        else if (m_parent)
            mul(local, m_parent->m, m_world);
        else
            std::memcpy(m_world, local, sizeof(m_world));
        m_position = Vec3{m_world[12], m_world[13], m_world[14]};
    }

    // The native plane: the water surface for a system held to it, else the engine's collision plane.
    void placePlane(pt::InstanceId id, const float* at)
    {
        if (!m_converted || !pt::alive(id))
            return;
        if (m_converted->forceToWater)
        {
            float level = 0.0f;
            if (waterLevel(at, level))
            {
                pt::Plane p;
                p.offset = -(level + m_converted->waterOffset);
                pt::setPlane(id, &p);
                return;
            }
        }
        pt::setPlane(id, m_hasPlane ? &m_plane : nullptr);
    }

    // The carriers of a system that emits systems: spawned over the emission time, moved by gravity
    // and quadratic drag, bounced on the engine's plane, each moving its child instance.
    void moveCarriers(float dt, float seconds)
    {
        const Converted::Carriers& k = m_converted->carriers;
        const Converted& c = *m_converted;
        Converted* child = k.child ? &convertedOf(k.child) : nullptr;
        // Spawns: the rate over the frame's part of the emission window, with the prewarm.
        if (m_emitting && child && pt::alive(child->emitter))
        {
            float span = dt;
            if (!m_prewarmed && m_clock >= c.delay)
            {
                span += k.prewarm;
                m_prewarmed = true;
            }
            const float from = std::max(m_clock - dt, c.delay);
            const float until = c.duration > 0.0f ? std::min(m_clock, c.delay + c.duration) : m_clock;
            if (until > from || span > dt)
            {
                m_spawnCarry += double(k.rate) * double(std::max(m_emitScale, 0.0f)) *
                                double(std::max(until - from, 0.0f) + (span - dt));
                while (m_spawnCarry >= 1.0 && m_carriers.size() < 256)
                {
                    m_spawnCarry -= 1.0;
                    spawnCarrier(*child, from, span - dt);
                }
            }
        }
        // Motion, in steps of at most a sixtieth of a second.
        for (Carrier& a : m_carriers)
        {
            if (a.age >= a.life)
                continue;
            float left = dt;
            while (left > 0.0f && a.age < a.life)
            {
                const float h = std::min(left, 1.0f / 60.0f);
                left -= h;
                a.age += h;
                const float t = std::min(a.age / a.life, 1.0f);
                const float g = std::min(std::max(cubic(k.gravityGraph, t), 0.0f), 1.0f) * k.gravity;
                const float drag = std::min(std::max(cubic(k.dragGraph, t), 0.0f), 1.0f) * k.drag;
                a.velocity[1] += g * h;
                const float speed = std::sqrt(a.velocity[0] * a.velocity[0] + a.velocity[1] * a.velocity[1] +
                                              a.velocity[2] * a.velocity[2]);
                const float keep = 1.0f / (1.0f + drag * speed * h);
                for (float& v : a.velocity)
                    v *= keep;
                for (int i = 0; i < 3; ++i)
                    a.position[i] += a.velocity[i] * h;
                if (k.collide && m_hasPlane)
                {
                    const float* n = m_plane.normal;
                    const float above = n[0] * a.position[0] + n[1] * a.position[1] + n[2] * a.position[2] + m_plane.offset;
                    const float vn = n[0] * a.velocity[0] + n[1] * a.velocity[1] + n[2] * a.velocity[2];
                    if (above < 0.0f && vn < 0.0f)
                        for (int i = 0; i < 3; ++i)
                        {
                            a.position[i] -= n[i] * above;
                            const float along = a.velocity[i] - n[i] * vn;
                            a.velocity[i] = along * k.slide - n[i] * vn * k.bounce;
                        }
                }
            }
            if (!pt::alive(a.child))
                continue;
            float transform[16];
            std::memcpy(transform, kIdentity, sizeof(transform));
            std::memcpy(transform + 12, a.position, sizeof(a.position));
            pt::setTransform(a.child, transform);
            const float inherited[3] = {a.velocity[0] * k.inherit, a.velocity[1] * k.inherit, a.velocity[2] * k.inherit};
            pt::setVelocity(a.child, inherited);
            pt::setTimeScale(a.child, m_paused ? 0.0f : std::max(m_ageScale, 0.0f));
            if (a.age >= a.life)
            {
                pt::release(a.child);
                a.child = pt::InstanceId();
            }
        }
        (void)seconds;
        // Carriers whose child has finished go.
        m_carriers.erase(std::remove_if(m_carriers.begin(), m_carriers.end(),
                                        [](const Carrier& a) { return a.age >= a.life && !pt::alive(a.child); }),
                         m_carriers.end());
    }

    void spawnCarrier(const Converted& child, float clockFrom, float prewarm)
    {
        const Converted::Carriers& k = m_converted->carriers;
        auto unit = [this]() {
            m_random = m_random * 1664525u + 1013904223u;
            return float(m_random >> 8) * (1.0f / 16777216.0f);
        };
        Carrier a;
        // A place within the ellipsoid of the emit radius, a direction in the cone, about the
        // instance's axes.
        float p[3];
        for (;;)
        {
            for (float& v : p)
                v = unit() * 2.0f - 1.0f;
            if (p[0] * p[0] + p[1] * p[1] + p[2] * p[2] <= 1.0f)
                break;
        }
        float local[3] = {p[0] * k.radius[0], p[1] * k.radius[1], p[2] * k.radius[2]};
        const float cosTheta = 1.0f + (k.coneCos - 1.0f) * unit();
        const float sinTheta = std::sqrt(std::max(1.0f - cosTheta * cosTheta, 0.0f));
        const float phi = unit() * 2.0f * kPi;
        const float* n = k.direction;
        const float up[3] = {std::fabs(n[1]) < 0.99f ? 0.0f : 1.0f, std::fabs(n[1]) < 0.99f ? 1.0f : 0.0f, 0.0f};
        float aAxis[3] = {up[1] * n[2] - up[2] * n[1], up[2] * n[0] - up[0] * n[2], up[0] * n[1] - up[1] * n[0]};
        const float al = std::sqrt(aAxis[0] * aAxis[0] + aAxis[1] * aAxis[1] + aAxis[2] * aAxis[2]);
        for (float& v : aAxis)
            v /= al > 0.0f ? al : 1.0f;
        const float bAxis[3] = {n[1] * aAxis[2] - n[2] * aAxis[1], n[2] * aAxis[0] - n[0] * aAxis[2],
                                n[0] * aAxis[1] - n[1] * aAxis[0]};
        float dir[3];
        for (int i = 0; i < 3; ++i)
            dir[i] = n[i] * cosTheta + (aAxis[i] * std::cos(phi) + bAxis[i] * std::sin(phi)) * sinTheta;
        // The emission time's speed graph.
        const Converted& c = *m_converted;
        float envelope = cubic(k.speedGraph, 0.0f);
        if (c.duration > 0.0f)
            envelope = cubic(k.speedGraph, std::min(std::max((clockFrom - c.delay) / c.duration, 0.0f), 1.0f));
        envelope = std::min(std::max(envelope, 0.0f), 1.0f);
        const float speed = (k.speed[0] + (k.speed[1] - k.speed[0]) * unit()) * envelope * std::max(m_emitSpeedScale, 0.0f);
        // Into the world through the instance's transform.
        const float* m = m_world;
        for (int i = 0; i < 3; ++i)
        {
            a.position[i] = local[0] * m[0 * 4 + i] + local[1] * m[1 * 4 + i] + local[2] * m[2 * 4 + i] + m[12 + i];
            a.velocity[i] = (dir[0] * m[0 * 4 + i] + dir[1] * m[1 * 4 + i] + dir[2] * m[2 * 4 + i]) * speed;
        }
        const float lv = std::sqrt(a.velocity[0] * a.velocity[0] + a.velocity[1] * a.velocity[1] + a.velocity[2] * a.velocity[2]);
        if (lv > 0.0f)
            for (float& v : a.velocity)
                v *= speed / lv;
        for (int i = 0; i < 3; ++i)
            a.velocity[i] += m_speed * (&m_speedDirection.x)[i];
        a.life = std::max(k.life[0] + (k.life[1] - k.life[0]) * unit(), 1e-3f);
        // A carrier of the prewarm starts at its share of it, moved there in a straight line.
        a.age = prewarm * unit();
        for (int i = 0; i < 3; ++i)
            a.position[i] += a.velocity[i] * a.age;
        float transform[16];
        std::memcpy(transform, kIdentity, sizeof(transform));
        std::memcpy(transform + 12, a.position, sizeof(a.position));
        pt::InstanceDesc d;
        d.emitter = child.emitter;
        d.transform = transform;
        d.layer = m_firstPerson ? pt::Layer::overlay : pt::Layer::world;
        d.opacity = m_alpha;
        d.timeScale = m_paused ? 0.0f : m_ageScale;
        a.child = pt::addInstance(d);
        m_carriers.push_back(a);
    }

    IParticleSystemTemplate* m_template;
    Converted* m_converted = nullptr;
    pt::InstanceId m_native;
    std::vector<Carrier> m_carriers;
    world::IEffectController* m_controller = nullptr;
    world::IObject* m_owner = nullptr;
    const Mat4* m_parent = nullptr;
    float m_local[16];
    float m_world[16];
    Vec3 m_position = {0, 0, 0};
    Vec3 m_speedDirection = {0, 0, 1};
    Vec3 m_extraVelocity = {0, 0, 0};
    Vec3 m_directionScale = {1, 1, 1};
    float m_speed = 0.0f;
    float m_alpha = 1.0f;
    float m_emitScale = 1.0f;
    float m_emitSpeedScale = 1.0f;
    float m_ageScale = 1.0f;
    float m_startAge = 0.0f;
    pt::Plane m_plane;
    bool m_hasPlane = false;
    bool m_active = false;      // counted by its effect controller as an emitter playing
    bool m_emitting = false;
    bool m_paused = false;
    bool m_detached = false;
    bool m_visible = true;
    bool m_firstPerson = false;
    bool m_prewarmed = false;
    float m_clock = 0.0f;       // since its start, on its clock
    double m_spawnCarry = 0.0;
    uint32_t m_random = 0x2545F491u;
    float m_gasAge = 0.0f;
    float m_gasRadius = 0.0f;
    void* m_player = nullptr;
    int m_materialId = -1;
};

void destroy(ParticleInstance* instance)
{
    delete instance;
}

} // namespace

IParticleSystemInstance* particleAdapterCreate(IParticleSystemTemplate* systemTemplate)
{
    if (!systemTemplate)
        return nullptr;
    const int type = systemTemplate->getSystemType();
    if (type < 0 || type > 4)
        return nullptr;
    ParticleInstance* const instance = new ParticleInstance(systemTemplate);
    state().instances.push_back(instance);
    return instance;
}

void particleAdapterRemove(IParticleSystemInstance* base)
{
    State& s = state();
    auto at = std::find(s.instances.begin(), s.instances.end(), base);
    if (at == s.instances.end())
        return;
    s.instances.erase(at);
    ParticleInstance* const instance = static_cast<ParticleInstance*>(base);
    if (instance->alive())
    {
        instance->leave();
        s.removed.push_back(instance);
    }
    else
    {
        instance->setEffectController(nullptr);
        instance->deactivate();
        s.doomed.push_back(instance);
    }
}

void particleAdapterReleaseAll()
{
    State& s = state();
    for (IParticleSystemInstance* i : s.instances)
        s.doomed.push_back(static_cast<ParticleInstance*>(i));
    for (ParticleInstance* i : s.removed)
        s.doomed.push_back(i);
    s.instances.clear();
    s.removed.clear();
    for (ParticleInstance* i : s.doomed)
        destroy(i);
    s.doomed.clear();
}

void particleAdapterUpdate(float seconds, unsigned int qualityLevel)
{
    State& s = state();
    s.quality = qualityLevel;
    for (ParticleInstance* i : s.doomed)
        destroy(i);
    s.doomed.clear();
    for (IParticleSystemInstance* base : s.instances)
    {
        ParticleInstance* const i = static_cast<ParticleInstance*>(base);
        i->update(seconds);
        if (i->active() && !i->alive())
            i->deactivate();
    }
    for (size_t k = s.removed.size(); k > 0; --k)
    {
        ParticleInstance* const i = s.removed[k - 1];
        i->update(seconds);
        if (!i->alive())
        {
            s.removed.erase(s.removed.begin() + std::ptrdiff_t(k - 1));
            destroy(i);
        }
    }
    if (::rendvk::gfx::Device* const device = ::rendvk::bridge::device())
    {
        device->addCount("particles adapter instances", uint32_t(s.instances.size()));
        device->addCount("particles adapter removed", uint32_t(s.removed.size()));
        device->addCount("particles adapter emitters", uint32_t(s.converted.size()));
    }
}

void particleAdapterPause(bool paused)
{
    State& s = state();
    s.paused = paused;
    for (IParticleSystemInstance* i : s.instances)
        i->setPaused(paused);
}

std::vector<IParticleSystemInstance*>* particleAdapterInstances()
{
    return &state().instances;
}

void particleAdapterSetQuality(unsigned int qualityLevel)
{
    state().quality = qualityLevel;
}

void particleAdapterUnload()
{
    State& s = state();
    particleAdapterReleaseAll();
    for (auto& entry : s.converted)
        pt::removeEmitter(entry.second.emitter);
    s.converted.clear();
    pt::clear();
    IGeometryTemplateManager* const manager =
        static_cast<IGeometryTemplateManager*>(static_cast<void*>(g_GeometryTemplateManager));
    if (manager)
        for (auto& entry : s.meshes)
            if (entry.second.bundled)
                manager->removeTemplate(::renddx9abi::makeHostString(kMeshPrefix + entry.first));
    s.meshes.clear();
    const pt::Stats left = pt::stats();
    std::fprintf(stderr, "[rend-vk] particles: unloaded, %u emitters, %u instances and %u ring slots left\n",
                 left.emitters, left.instances, left.ringSlots);
}

} // namespace geom
} // namespace hfe
} // namespace dice
