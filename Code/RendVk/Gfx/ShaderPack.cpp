// rend-rewrite: see ShaderPack.h.
#include "ShaderPack.h"

#include <cstdio>
#include <cstring>

namespace rendvk {
namespace gfx {

namespace {

constexpr char kMagic[8] = {'B', 'F', '2', 'S', 'P', 'A', 'K', '\0'};
constexpr size_t kCompilerSize = 32;
constexpr size_t kNameSize = 48;
constexpr size_t kHeaderSize = 8 + 4 + 4 + kCompilerSize;
constexpr size_t kEntrySize = kNameSize + 4 + 4;
constexpr uint32_t kSpirvMagic = 0x07230203u;

void logf(const char* path, const char* what)
{
    std::fprintf(stderr, "[rend-vk] gfx: shader pack %s: %s\n", path, what);
    std::fflush(stderr);
}

uint32_t readU32(const unsigned char* p)
{
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
           static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

// A NUL-padded fixed-size string; empty if it has no NUL.
std::string readName(const unsigned char* p, size_t size)
{
    const void* end = std::memchr(p, '\0', size);
    if (!end)
        return std::string();
    return std::string(reinterpret_cast<const char*>(p), static_cast<const unsigned char*>(end) - p);
}

} // namespace

std::unique_ptr<ShaderPack> ShaderPack::load(const std::string& path)
{
    const char* p = path.c_str();
    std::FILE* file = std::fopen(p, "rb");
    if (!file)
    {
        logf(p, "cannot be opened");
        return nullptr;
    }
    std::unique_ptr<ShaderPack> pack(new ShaderPack());
    pack->path_ = path;

    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    if (size < static_cast<long>(kHeaderSize) || size % 4 != 0)
    {
        std::fclose(file);
        logf(p, "has a bad size");
        return nullptr;
    }
    pack->words_.resize(static_cast<size_t>(size) / 4);
    const size_t read = std::fread(pack->words_.data(), 1, static_cast<size_t>(size), file);
    std::fclose(file);
    if (read != static_cast<size_t>(size))
    {
        logf(p, "could not be read");
        return nullptr;
    }

    const auto* bytes = reinterpret_cast<const unsigned char*>(pack->words_.data());
    if (std::memcmp(bytes, kMagic, sizeof(kMagic)) != 0)
    {
        logf(p, "is not a shader pack");
        return nullptr;
    }
    if (readU32(bytes + 8) != kShaderPackVersion)
    {
        logf(p, "has another version; rebuild it");
        return nullptr;
    }
    const uint32_t count = readU32(bytes + 12);
    pack->compiler_ = readName(bytes + 16, kCompilerSize);
    if (count > (static_cast<size_t>(size) - kHeaderSize) / kEntrySize)
    {
        logf(p, "has a bad module count");
        return nullptr;
    }

    for (uint32_t i = 0; i < count; ++i)
    {
        const unsigned char* entry = bytes + kHeaderSize + i * kEntrySize;
        ShaderModuleData module;
        module.name = readName(entry, kNameSize);
        const uint32_t offset = readU32(entry + kNameSize);
        const uint32_t length = readU32(entry + kNameSize + 4);
        if (module.name.empty() || pack->find(module.name.c_str()))
        {
            logf(p, "has a missing or repeated module name");
            return nullptr;
        }
        if (offset % 4 != 0 || length % 4 != 0 || length < 20 || offset > static_cast<size_t>(size) ||
            length > static_cast<size_t>(size) - offset)
        {
            logf(p, "has a module outside the file");
            return nullptr;
        }
        module.words = pack->words_.data() + offset / 4;
        module.wordCount = length / 4;
        if (module.words[0] != kSpirvMagic)
        {
            logf(p, "has a module that is not SPIR-V");
            return nullptr;
        }
        pack->modules_.push_back(std::move(module));
    }
    return pack;
}

const ShaderModuleData* ShaderPack::find(const char* name) const
{
    for (const ShaderModuleData& m : modules_)
        if (m.name == name)
            return &m;
    return nullptr;
}

} // namespace gfx
} // namespace rendvk
