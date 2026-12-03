// rend-rewrite M5.10: the particles' adapter, the engine's particle systems over native particles
// (Particle/Particle.h). Retail layer (README, Rules). Design: docs/subsystems/renderer/ (M5.10, M5
// decisions 18 to 20).
//
// Retail's ParticleSystemManager stays registered for what is not a particle: its settings, its
// console rows and its template registries (the engine creates and fills the templates through it).
// Its instance calls forward here in the Vulkan build (Geom/ParticleSystem/ParticleSystemManager.cpp,
// BF2_REND_VK arms), so retail's instances, pools and CPU simulation never run:
//
// - Each template is converted once, at the first instance of it, into a native emitter: its
//   spawning, shape, ranges, forces, cubic graphs (sampled into curve keys), collision, texture
//   frames, light and draw mode (sprites as billboards or velocity-aligned quads, trails as ribbons,
//   non-screen-aligned systems as oriented quads, alpha-blended mesh particles as GPU-scene meshes
//   and additive ones as emissive velocity-aligned quads). A mesh particle's geometry, a
//   .bundledMesh, is loaded a second time as a bundled template, which the bundled import brings into
//   the GPU scene.
// - Each instance the engine creates is one object answering every slot the engine calls
//   (IParticleSystemInstance), over a native instance it places each update from its owner's visual
//   transform; its state (emitting, finished, the gas cloud's radius, the effect controller's count
//   of emitters playing) is known on the CPU from the template's settings, never read back.
// - A system that emits systems (type 3) moves its carriers on the CPU, each owning a native instance
//   of its child template (decision 19).
#ifndef RENDVK_ADAPTER_PARTICLES_H
#define RENDVK_ADAPTER_PARTICLES_H

#include <vector>

namespace dice {
namespace hfe {

class IBase;

namespace geom {

class IParticleSystemInstance;
class IParticleSystemTemplate;

// IParticleSystemManager +0x14: a new instance of `systemTemplate` (null for a null template or an
// unknown type), listed in particleAdapterInstances.
IParticleSystemInstance* particleAdapterCreate(IParticleSystemTemplate* systemTemplate);
// +0x18: an instance with live particles stops, leaves its owner and goes once they are gone; one
// without goes at the next update.
void particleAdapterRemove(IParticleSystemInstance* instance);
// +0x24: every instance goes at once.
void particleAdapterReleaseAll();
// +0x28: the frame's update: instances placed and scaled, carriers moved, finished instances
// deactivated and removed ones destroyed. `qualityLevel` is the manager's effects quality (a
// template above it does not start).
void particleAdapterUpdate(float seconds, unsigned int qualityLevel);
// +0x34: pauses (or resumes) every instance.
void particleAdapterPause(bool paused);
// +0x38: the live instances the engine created, which BF2.exe reads directly (the gas-cloud scan).
std::vector<IParticleSystemInstance*>* particleAdapterInstances();
// +0x3C: the effects quality a start compares templates against.
void particleAdapterSetQuality(unsigned int qualityLevel);
// The level's unload, before the templates are destroyed: every instance and converted emitter goes,
// with the mesh particles' bundled templates.
void particleAdapterUnload();

} // namespace geom
} // namespace hfe
} // namespace dice

#endif // RENDVK_ADAPTER_PARTICLES_H
