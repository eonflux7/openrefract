// rend-rewrite: the shader pack, the build's compiled shaders in one file.
//
// The build compiles each Code/RendVk/Shaders/*.slang into one SPIR-V module that holds all of the
// file's entry points under their source names, and tools/rendvk/pack_shaders.py packs the modules
// into <client binary dir>/rendvk/shaders.pak. Modules are named after their source file without
// the extension.
//
// File layout, little-endian, every field 4-byte aligned:
//   char   magic[8]        "BF2SPAK" and a NUL
//   uint32 version         kShaderPackVersion
//   uint32 count           number of modules
//   char   compiler[32]    slangc version that built the pack, NUL-padded
//   Entry  entries[count]  char name[48] (NUL-padded), uint32 offset, uint32 size (bytes)
//   SPIR-V words           each module at its offset from the start of the file
//
// No Vulkan types: the device turns modules into pipelines (Device.cpp).
#ifndef RENDVK_GFX_SHADERPACK_H
#define RENDVK_GFX_SHADERPACK_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rendvk {
namespace gfx {

constexpr uint32_t kShaderPackVersion = 1;

struct ShaderModuleData
{
    std::string name;
    const uint32_t* words = nullptr;  // points into the pack, which owns it
    size_t wordCount = 0;
};

class ShaderPack
{
public:
    // Reads and checks a pack: magic, version, bounds, alignment, unique names and the SPIR-V
    // magic of each module. Returns null, after logging why, if any check fails.
    static std::unique_ptr<ShaderPack> load(const std::string& path);

    // The module named `name`, or null.
    const ShaderModuleData* find(const char* name) const;

    const std::string& path() const { return path_; }
    const std::string& compiler() const { return compiler_; }
    size_t moduleCount() const { return modules_.size(); }

private:
    ShaderPack() = default;

    std::string path_;
    std::string compiler_;
    std::vector<uint32_t> words_;  // the whole file
    std::vector<ShaderModuleData> modules_;
};

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_SHADERPACK_H
