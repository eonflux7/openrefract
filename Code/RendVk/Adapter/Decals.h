// rend-rewrite M5.8: the decals' adapter, the engine's decal objects over native decals
// (Decal/Decal.h). Retail layer (README, Rules). Design: docs/subsystems/renderer/ (M5.8).
//
// Retail's DecalManager and DecalObject keep their bookkeeping (the record pool, each object's ring
// and static list, ids, ages, the time to live); only the geometry DecalObject::add built by clipping
// a quad to the hit collision face or terrain cell is replaced (Geom/DecalSystem/DecalObject.cpp, a
// BF2_REND_VK arm): each record becomes a native decal, a box around the quad, attached to the GPU
// scene instance of the hit object's geometry (to the joint of its part for a vehicle's part) or, for
// the ground's decal object, a world decal. A record freed by the pool (DecalManager.h, freeRecord)
// removes its decal. The drawn-last-frame test add makes, and the flag retail's renderer cleared each
// frame after its draw, are answered from the GPU scene's visibility bits (gpuscene::wasVisible).
#ifndef RENDVK_ADAPTER_DECALS_H
#define RENDVK_ADAPTER_DECALS_H

namespace dice {
namespace hfe {

struct Mat4;

namespace dx9rend {
struct EngineTexture;
}

namespace world {
class IObject;
}

namespace geom {

class DecalObject;
struct DecalRecord;

// The quad DecalObject::add sets up (setupQuad): its rotation about the hit's normal, its half
// size, its window of the texture (origin and extent; v grows against the quad's z), its colour
// (D3DCOLOR) and texture.
struct DecalShape
{
    float cosine = 1.0f;
    float sine = 0.0f;
    float size = 0.0f;
    float uvOrigin[2] = {0.0f, 0.0f};
    float uvExtent[2] = {1.0f, 1.0f};
    unsigned int diffuse = 0xFFFFFFFFu;
    dx9rend::EngineTexture* texture = nullptr;
};

// Makes the native decal of `record`, added to `object` (owned by `owner`, null for the ground's)
// at the world transform `transform` (row 1 the surface's normal, row 3 the hit point). `isStatic`:
// a static decal, which lives until removed. False when no decal could be made (no texture, the
// owner has no instance in the GPU scene): add then frees the record and answers 0.
bool decalAdapterAdd(DecalObject* object, DecalRecord* record, world::IObject* owner, const Mat4& transform,
                     const DecalShape& shape, bool isStatic);

// The record went back to the pool: its decal is removed.
void decalAdapterFreed(DecalRecord* record);

// The pool was relinked whole (DecalManager::resetPool): every decal is removed.
void decalAdapterReset();

// Whether `owner`'s geometry was drawn in a recent frame (the GPU's visibility bits).
bool decalAdapterOwnerDrawn(world::IObject* owner);

// The frame's tick, in the world half where retail drew its decals: the decal objects holding
// decals take whether their owner was drawn as their visible flag (retail's renderer cleared it
// after its draw, and the engine's walk set it), and the decals' clock advances by `seconds`.
// `enabled` is the render switch of the decal pass; while it is off decals are not drawn.
void decalAdapterFrame(float seconds, bool enabled);

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // RENDVK_ADAPTER_DECALS_H
