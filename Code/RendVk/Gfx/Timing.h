// rend-rewrite: per-frame timing for the graphics layer (BF2_REND_VK_TIMING).
//
// When BF2_REND_VK_TIMING names a file, the device writes one line per presented frame: the CPU
// frame time, the time the CPU spent blocked in the device, the GPU time of the frame's commands
// and of each pass, and a label the caller sets (Device::setTimingLabel). GPU times come from
// timestamp queries written around each submission and each pass; they are read when the frame's
// slot is reused, two frames later, so each line is written about two frames after its present.
// tools/rendvk/frametimes.py summarises a file. Never included outside Code/RendVk/Gfx.
#ifndef RENDVK_GFX_TIMING_H
#define RENDVK_GFX_TIMING_H

#include <vulkan/vulkan.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace rendvk {
namespace gfx {

class FrameTimer
{
public:
    // Opens the file BF2_REND_VK_TIMING names and creates a query pool per frame slot. Returns null
    // when the variable is unset, or after logging why, when the file cannot be written. Without
    // timestamp support on the queue the timer still writes CPU times, with GPU times of zero.
    static FrameTimer* create(VkDevice device, VkPhysicalDevice gpu, uint32_t queueFamily, uint32_t slots);

    // Destroys the query pools; the device must be idle. Logs how many frames were written.
    void destroy(VkDevice device);

    // A command buffer of `slot` starts. The first one of a frame (`frameStart`) resets the slot's
    // queries; a later one is the continuation after Device::finish.
    void beginCommands(VkCommandBuffer cmd, uint32_t slot, bool frameStart);
    // The command buffer of `slot` is about to end.
    void endCommands(VkCommandBuffer cmd, uint32_t slot);
    // Around a pass that records commands (not a skipped one). Passes of one name are summed.
    void beginPass(VkCommandBuffer cmd, uint32_t slot, const std::string& name);
    void endPass(VkCommandBuffer cmd, uint32_t slot);
    // Around part of a pass's commands (or of the commands between passes), timed and written like
    // a pass under `name`; spans do not nest in one another (M4.7).
    void beginSpan(VkCommandBuffer cmd, uint32_t slot, const std::string& name);
    void endSpan(VkCommandBuffer cmd, uint32_t slot);

    // The CPU is blocked in the device (a fence or semaphore wait, image acquisition, the present)
    // from waitBegin to waitEnd. Nested calls count once.
    void waitBegin();
    void waitEnd();

    // The frame recorded in `slot` has been submitted and presented: its CPU times end now.
    void presented(uint32_t slot);

    // The GPU has finished everything submitted from `slot`: reads its queries and writes the
    // frame's line, if it has one waiting.
    void collect(VkDevice device, uint32_t slot);

    // The label written with the frames presented from now on.
    void setLabel(const char* label) { label_ = label ? label : ""; }
    // CPU time of a named part of the frame being built, written as "cpu:<name>" (Device::addCpuTime).
    void addCpu(const char* name, double ms);
    // A count of the frame being built, written as "n:<name>=<value>" (Device::addCount).
    void addCount(const char* name, uint64_t value);

private:
    using Clock = std::chrono::steady_clock;

    enum class MarkKind : uint8_t { commandsBegin, commandsEnd, passBegin, passEnd, spanBegin, spanEnd };
    struct Mark
    {
        uint32_t query;
        MarkKind kind;
        std::string name;  // passBegin and spanBegin only
    };
    struct Slot
    {
        VkQueryPool pool = VK_NULL_HANDLE;
        uint32_t used = 0;
        bool overflow = false;  // a pass was not timed: the pool was full
        bool pending = false;   // presented and not yet collected
        std::vector<Mark> marks;
        uint64_t frame = 0;
        double intervalMs = 0.0;
        double waitMs = 0.0;
        std::string label;
        std::vector<std::pair<std::string, std::pair<double, uint32_t>>> cpu;  // name: ms, calls
        std::vector<std::pair<std::string, uint64_t>> counts;
    };

    bool mark(VkCommandBuffer cmd, Slot& s, MarkKind kind, const std::string& name, uint32_t reserve);

    std::FILE* file_ = nullptr;
    std::vector<Slot> slots_;
    bool timestamps_ = false;
    double tickMs_ = 0.0;          // milliseconds per timestamp tick
    uint64_t validMask_ = 0;       // the bits of a timestamp the queue writes
    std::string label_;
    uint64_t frames_ = 0;          // presents so far
    uint64_t written_ = 0;         // lines written
    bool haveLastPresent_ = false;
    Clock::time_point lastPresent_;
    int waitDepth_ = 0;
    Clock::time_point waitStart_;
    double waitMs_ = 0.0;          // blocked since the last present
    std::vector<std::pair<std::string, std::pair<double, uint32_t>>> cpu_;  // since the last present
    std::vector<std::pair<std::string, uint64_t>> counts_;                  // since the last present
};

// Counts the time of its scope as blocked in the device; does nothing without a timer.
class TimerWait
{
public:
    explicit TimerWait(FrameTimer* timer) : timer_(timer)
    {
        if (timer_)
            timer_->waitBegin();
    }
    ~TimerWait()
    {
        if (timer_)
            timer_->waitEnd();
    }
    TimerWait(const TimerWait&) = delete;
    TimerWait& operator=(const TimerWait&) = delete;

private:
    FrameTimer* timer_;
};

} // namespace gfx
} // namespace rendvk

#endif // RENDVK_GFX_TIMING_H
