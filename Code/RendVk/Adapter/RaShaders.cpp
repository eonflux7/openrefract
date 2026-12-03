// rend-rewrite M6.17: the Ra side of the Vulkan build. Retail layer (README, Rules; decision 12).
//
// The Vulkan flavour replaces RendDX9/Ra/RaShader.cpp and Ra/RaShaderPermutator.cpp with this
// unit. The parameter blocks the mesh renderers keep per instance and the vertex-element
// descriptors are CPU data and stay retail's (Ra/RaParameterBlocksShared.inc). No Ra shader is
// built: the import translates the templates' own technique bits into native materials, and the
// Vulkan build discards the render queues every frame, so
//
// - getShader answers none (the technique tables keep their keys with no shader, as the static
//   meshes' have since M2.7), and raLoadAllShaders loads nothing;
// - a shader's queue methods, which only a queue flush reaches, stop: no shader exists to call
//   them on.
#include "../../RendDX9Abi/ThunkAbi.h"
#include "../../BF2/RendDX9/Ra/RaShader.h"
#include "../../BF2/Core/StringUtil.h"
#include "../../BF2/RendDX9/Texture.h"
#include "../../BF2/Geom/MeshTemplate.h"
#include "../../RendDX9Abi/BfMemory.h"
#include "../../RendDX9Abi/D3dx9Sdk.h"
#include "../../RendDX9Abi/Frontier.h"
#include "../../RendDX9Abi/HfeAbi.h"
#include "../../RendDX9Abi/PluginAbi.h"
#include "../../RendDX9Abi/PluginEntry.h"

#include <cstdio>
#include <cstdlib>
#include <new>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace dice {
namespace hfe {
namespace dx9rend {

extern void* g_raShaderConstants;   // RenderQueues.cpp
extern void* g_rendererBase;

namespace Ra {

#include "../../BF2/RendDX9/Ra/RaParameterBlocksShared.inc"

namespace {

[[noreturn]] void noShader(const char* method)
{
    std::fprintf(stderr, "[FRONTIER] dice::hfe::dx9rend::Ra::RaShader::%s reached: the Vulkan build "
                         "builds no Ra shader\n", method);
    std::fflush(stderr);
    std::abort();
}

} // anonymous namespace

RaShader* getShader(RaShaderTable*, const std::string&, bool)
{
    return 0;
}

RaShader* findOrCreateShader(RaShaderTable*, const std::string&, bool)
{
    return 0;
}

int raLoadAllShaders(RaShaderTable*, unsigned char)
{
    return 0;
}

bool RaShader::slot04() { noShader("slot04"); }
bool RaShader::build() { noShader("build"); }
unsigned int RaShader::begin(RenderQueueEntry*) { noShader("begin"); }
void RaShader::end() { noShader("end"); }
void RaShader::beginPass(unsigned int) { noShader("beginPass"); }
void RaShader::endPass() { noShader("endPass"); }
void RaShader::applyInstanceParameters(RenderQueueEntry*) { noShader("applyInstanceParameters"); }
void RaShader::applyTemplateParameters(RenderQueueEntry*) { noShader("applyTemplateParameters"); }
void RaShader::draw(RenderQueueEntry*) { noShader("draw"); }

} // namespace Ra
} // namespace dx9rend
} // namespace hfe
} // namespace dice
