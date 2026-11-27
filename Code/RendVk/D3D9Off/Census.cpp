// rend-rewrite: the draw and resource census; see Census.h.
#include "Census.h"

#include <dlfcn.h>
#include <execinfo.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace rendvk {
namespace d3d9off {
namespace census {

namespace {

// Deep enough to reach the content owner of a texture load or buffer creation through the
// texture manager, D3DX and the forwarding layer.
constexpr int kDepth = 18;

struct Path
{
    std::string method, technique, target;
    std::vector<void*> stack;
    unsigned long calls = 0;
    unsigned long long bytes = 0;
    std::vector<std::pair<unsigned long, unsigned long>> frames;   // (frame, calls in it)
};

struct State
{
    std::mutex mutex;
    const char* file = nullptr;
    std::string technique;            // "-" outside an effect pass
    unsigned long frame = 0;          // presents so far
    std::map<std::string, std::size_t> index;
    std::vector<Path> paths;
};

State& state()
{
    static State* s = new State();    // never destroyed: the exit handler still uses it
    return *s;
}

void write(bool report)
{
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    FILE* f = std::fopen(s.file, "w");
    if (!f)
    {
        std::fprintf(stderr, "[rend-vk] census: cannot write %s\n", s.file);
        return;
    }
    std::fprintf(f, "census 2\npresents %lu\n", s.frame);
    for (std::size_t i = 0; i < s.paths.size(); ++i)
    {
        const Path& p = s.paths[i];
        std::fprintf(f, "path %zu calls %lu frames %zu bytes %llu\n", i, p.calls, p.frames.size(), p.bytes);
        std::fprintf(f, "  method %s\n  technique %s\n  target %s\n  stack", p.method.c_str(),
                     p.technique.c_str(), p.target.c_str());
        for (void* a : p.stack)
        {
            Dl_info info;
            if (dladdr(a, &info) && info.dli_fname)
                std::fprintf(f, " %s+0x%lx", info.dli_fname,
                             static_cast<unsigned long>(static_cast<char*>(a) - static_cast<char*>(info.dli_fbase)));
            else
                std::fprintf(f, " ?+0x%lx", reinterpret_cast<unsigned long>(a));
        }
        std::fprintf(f, "\n  counts");
        for (const auto& fc : p.frames)
            std::fprintf(f, " %lu:%lu", fc.first, fc.second);
        std::fprintf(f, "\n");
    }
    std::fclose(f);
    if (!report)
        return;
    std::fprintf(stderr, "[rend-vk] census: %zu paths over %lu presents written to %s\n", s.paths.size(),
                 s.frame, s.file);
    std::fflush(stderr);
}

} // namespace

bool enabled()
{
    static const bool on = [] {
        const char* file = std::getenv("BF2_REND_VK_CENSUS");
        if (!file || !*file)
            return false;
        State& s = state();
        s.file = file;
        s.technique = "-";
        std::atexit([] { write(true); });
        std::fprintf(stderr, "[rend-vk] census: on, writing %s at exit\n", file);
        std::fflush(stderr);
        return true;
    }();
    return on;
}

void record(const char* method, const char* target, unsigned long long bytes)
{
    void* stack[kDepth + 1];
    const int depth = backtrace(stack, kDepth + 1);
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    std::string key = method;
    key += '\n';
    key += s.technique;
    key += '\n';
    key += target ? target : "-";
    key += '\n';
    key.append(reinterpret_cast<const char*>(stack + 1), sizeof(void*) * static_cast<std::size_t>(depth - 1));
    auto it = s.index.find(key);
    if (it == s.index.end())
    {
        Path p;
        p.method = method;
        p.technique = s.technique;
        p.target = target ? target : "-";
        p.stack.assign(stack + 1, stack + depth);
        it = s.index.emplace(std::move(key), s.paths.size()).first;
        s.paths.push_back(std::move(p));
    }
    Path& p = s.paths[it->second];
    ++p.calls;
    p.bytes += bytes;
    if (p.frames.empty() || p.frames.back().first != s.frame)
        p.frames.emplace_back(s.frame, 0);
    ++p.frames.back().second;
}

void present()
{
    State& s = state();
    unsigned long frame;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        frame = ++s.frame;
    }
    // The present count goes to the log every 25 frames, so census.py can place the input
    // script's phase lines (which count main-loop frames, not presents) by log order.
    if (frame % 25 == 0)
    {
        std::fprintf(stderr, "[rend-vk] census: present %lu\n", frame);
        std::fflush(stderr);
    }
    // Written every 1000 frames too, so a run that crashes keeps most of its census.
    if (frame % 1000 == 0)
        write(false);
}

} // namespace census
} // namespace d3d9off
} // namespace rendvk

extern "C" void rendvk_census_pass(const char* effect, const char* technique, unsigned pass)
{
    using namespace rendvk::d3d9off::census;
    if (!enabled())
        return;
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!technique)
    {
        s.technique = "-";
        return;
    }
    s.technique = technique;
    s.technique += '#';
    s.technique += std::to_string(pass);
    s.technique += " (";
    s.technique += effect ? effect : "?";
    s.technique += ')';
}
