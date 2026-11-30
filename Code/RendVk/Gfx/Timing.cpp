// rend-rewrite: per-frame timing (Timing.h).
#include "Timing.h"

#include "DeviceImpl.h"

#include <cstdlib>
#include <map>

namespace rendvk {
namespace gfx {

namespace {

// Queries per slot: two for each command buffer and two for each pass. A frame with more passes
// than fit keeps its command-buffer times and marks its line as incomplete.
constexpr uint32_t kQueriesPerSlot = 1024;
// Kept free for the command-buffer marks after a full pool: a finish continuation and the end.
constexpr uint32_t kReservedQueries = 4;

} // namespace

FrameTimer* FrameTimer::create(VkDevice device, VkPhysicalDevice gpu, uint32_t queueFamily, uint32_t slots)
{
    const char* path = std::getenv("BF2_REND_VK_TIMING");
    if (!path || !*path)
        return nullptr;
    std::FILE* file = std::fopen(path, "w");
    if (!file)
    {
        logf("timing: cannot write %s; timing off", path);
        return nullptr;
    }

    FrameTimer* t = new FrameTimer();
    t->file_ = file;
    t->slots_.resize(slots);

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families.data());
    const uint32_t validBits = queueFamily < count ? families[queueFamily].timestampValidBits : 0;
    if (validBits == 0 || props.limits.timestampPeriod <= 0.0f)
        logf("timing: the queue writes no timestamps; GPU times are zero");
    else
    {
        t->timestamps_ = true;
        t->tickMs_ = props.limits.timestampPeriod / 1.0e6;
        t->validMask_ = validBits >= 64 ? ~0ull : (1ull << validBits) - 1;
        for (Slot& s : t->slots_)
        {
            VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = kQueriesPerSlot;
            if (!check(vkCreateQueryPool(device, &info, nullptr, &s.pool), "vkCreateQueryPool"))
            {
                t->destroy(device);
                return nullptr;
            }
        }
    }
    std::fprintf(file,
                 "# rend-vk frame timing 1: %s, timestamp period %.3f ns\n"
                 "# frame\tlabel\tinterval_ms\tcpu_ms\twait_ms\tgpu_ms\tcomplete\tpass=ms/count...\tcpu:part=ms/count...\tn:count=value...\n",
                 props.deviceName, props.limits.timestampPeriod);
    std::fflush(file);
    logf("timing: writing frame times to %s", path);
    return t;
}

void FrameTimer::destroy(VkDevice device)
{
    for (Slot& s : slots_)
        if (s.pool)
        {
            vkDestroyQueryPool(device, s.pool, nullptr);
            s.pool = VK_NULL_HANDLE;
        }
    if (file_)
    {
        std::fclose(file_);
        file_ = nullptr;
        logf("timing: %llu frames written", static_cast<unsigned long long>(written_));
    }
}

bool FrameTimer::mark(VkCommandBuffer cmd, Slot& s, MarkKind kind, const std::string& name, uint32_t reserve)
{
    if (!timestamps_)
        return false;
    if (s.used + reserve > kQueriesPerSlot)
    {
        s.overflow = true;
        return false;
    }
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, s.pool, s.used);
    s.marks.push_back(Mark{s.used, kind, name});
    ++s.used;
    return true;
}

void FrameTimer::beginCommands(VkCommandBuffer cmd, uint32_t slot, bool frameStart)
{
    Slot& s = slots_[slot];
    if (frameStart)
    {
        if (timestamps_)
            vkCmdResetQueryPool(cmd, s.pool, 0, kQueriesPerSlot);
        s.used = 0;
        s.overflow = false;
        s.marks.clear();
    }
    mark(cmd, s, MarkKind::commandsBegin, std::string(), 2);
}

void FrameTimer::endCommands(VkCommandBuffer cmd, uint32_t slot)
{
    mark(cmd, slots_[slot], MarkKind::commandsEnd, std::string(), 1);
}

void FrameTimer::beginPass(VkCommandBuffer cmd, uint32_t slot, const std::string& name)
{
    mark(cmd, slots_[slot], MarkKind::passBegin, name, 2 + kReservedQueries);
}

void FrameTimer::endPass(VkCommandBuffer cmd, uint32_t slot)
{
    Slot& s = slots_[slot];
    // Only a pass whose beginning was marked gets an end; the spans inside it are passed over.
    auto it = s.marks.rbegin();
    while (it != s.marks.rend() && (it->kind == MarkKind::spanBegin || it->kind == MarkKind::spanEnd))
        ++it;
    if (it != s.marks.rend() && it->kind == MarkKind::passBegin)
        mark(cmd, s, MarkKind::passEnd, std::string(), 1);
}

void FrameTimer::beginSpan(VkCommandBuffer cmd, uint32_t slot, const std::string& name)
{
    // Room for the span's end and the end of the pass around it, besides the reserved ones.
    mark(cmd, slots_[slot], MarkKind::spanBegin, name, 3 + kReservedQueries);
}

void FrameTimer::endSpan(VkCommandBuffer cmd, uint32_t slot)
{
    Slot& s = slots_[slot];
    // Only a span whose beginning was marked gets an end; one query stays for the pass's end.
    if (!s.marks.empty() && s.marks.back().kind == MarkKind::spanBegin)
        mark(cmd, s, MarkKind::spanEnd, std::string(), 2);
}

void FrameTimer::waitBegin()
{
    if (waitDepth_++ == 0)
        waitStart_ = Clock::now();
}

void FrameTimer::waitEnd()
{
    if (--waitDepth_ == 0)
        waitMs_ += std::chrono::duration<double, std::milli>(Clock::now() - waitStart_).count();
}

void FrameTimer::addCpu(const char* name, double ms)
{
    for (auto& c : cpu_)
        if (c.first == name)
        {
            c.second.first += ms;
            ++c.second.second;
            return;
        }
    cpu_.emplace_back(name, std::make_pair(ms, 1u));
}

void FrameTimer::addCount(const char* name, uint64_t value)
{
    for (auto& c : counts_)
        if (c.first == name)
        {
            c.second = value;
            return;
        }
    counts_.emplace_back(name, value);
}

void FrameTimer::presented(uint32_t slot)
{
    const Clock::time_point now = Clock::now();
    Slot& s = slots_[slot];
    s.frame = ++frames_;
    s.intervalMs = haveLastPresent_ ? std::chrono::duration<double, std::milli>(now - lastPresent_).count() : 0.0;
    s.waitMs = waitMs_;
    s.label = label_;
    s.cpu.swap(cpu_);
    cpu_.clear();
    s.counts.swap(counts_);
    counts_.clear();
    s.pending = true;
    lastPresent_ = now;
    haveLastPresent_ = true;
    waitMs_ = 0.0;
}

void FrameTimer::collect(VkDevice device, uint32_t slot)
{
    Slot& s = slots_[slot];
    if (!s.pending)
        return;
    s.pending = false;

    std::vector<uint64_t> ticks(s.used);
    bool gpu = timestamps_ && s.used > 0;
    if (gpu)
    {
        const VkResult r = vkGetQueryPoolResults(device, s.pool, 0, s.used, ticks.size() * sizeof(uint64_t),
                                                 ticks.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
        if (r != VK_SUCCESS)
        {
            logf("timing: frame %llu: timestamps not available (%d)", static_cast<unsigned long long>(s.frame),
                 static_cast<int>(r));
            gpu = false;
        }
    }

    double gpuMs = 0.0;
    std::map<std::string, std::pair<double, uint32_t>> passes;  // by name: milliseconds and count
    std::vector<std::string> order;
    if (gpu)
    {
        uint64_t commandsStart = 0, passStart = 0, spanStart = 0;
        const std::string* passName = nullptr;
        const std::string* spanName = nullptr;
        const auto add = [&](const std::string& name, uint64_t start, uint64_t end) {
            auto it = passes.find(name);
            if (it == passes.end())
            {
                it = passes.emplace(name, std::make_pair(0.0, 0u)).first;
                order.push_back(name);
            }
            it->second.first += ((end - start) & validMask_) * tickMs_;
            ++it->second.second;
        };
        for (const Mark& m : s.marks)
        {
            const uint64_t t = ticks[m.query];
            switch (m.kind)
            {
            case MarkKind::commandsBegin: commandsStart = t; break;
            case MarkKind::commandsEnd: gpuMs += ((t - commandsStart) & validMask_) * tickMs_; break;
            case MarkKind::passBegin:
                passStart = t;
                passName = &m.name;
                break;
            case MarkKind::passEnd:
                if (passName)
                    add(*passName, passStart, t);
                passName = nullptr;
                break;
            case MarkKind::spanBegin:
                spanStart = t;
                spanName = &m.name;
                break;
            case MarkKind::spanEnd:
                if (spanName)
                    add(*spanName, spanStart, t);
                spanName = nullptr;
                break;
            }
        }
    }

    const double cpuMs = s.intervalMs > s.waitMs ? s.intervalMs - s.waitMs : 0.0;
    std::fprintf(file_, "%llu\t%s\t%.3f\t%.3f\t%.3f\t%.3f\t%d", static_cast<unsigned long long>(s.frame),
                 s.label.empty() ? "-" : s.label.c_str(), s.intervalMs, cpuMs, s.waitMs, gpuMs,
                 gpu && !s.overflow ? 1 : 0);
    for (const std::string& name : order)
    {
        const auto& p = passes[name];
        std::fprintf(file_, "\t%s=%.3f/%u", name.c_str(), p.first, p.second);
    }
    for (const auto& c : s.cpu)
        std::fprintf(file_, "\tcpu:%s=%.3f/%u", c.first.c_str(), c.second.first, c.second.second);
    for (const auto& c : s.counts)
        std::fprintf(file_, "\tn:%s=%llu", c.first.c_str(), static_cast<unsigned long long>(c.second));
    std::fputc('\n', file_);
    // Every line: a run ended by the window's close button never destroys the device.
    std::fflush(file_);
    ++written_;
}

} // namespace gfx
} // namespace rendvk
