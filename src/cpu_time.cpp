#include "cpu_time.h"

#include <algorithm>

namespace coreprobe {
namespace {

// The value at `time`, which lies between two neighbouring updates.
std::uint64_t value_between(const CpuUpdate& previous, const CpuUpdate& next,
                            std::uint64_t time_ns) {
    const std::uint64_t remaining = next.time_ns - time_ns;
    const std::uint64_t running = next.cpu_ns > remaining ? next.cpu_ns - remaining : 0;
    return std::max(previous.cpu_ns, running);
}

}  // namespace

std::uint64_t rebuild_cpu_time(SampleBuffer& samples, const CpuUpdateBuffer& updates) {
    if (updates.size() < 2) {
        for (std::size_t i = 0; i < samples.size(); ++i) samples[i].cpu_ns = 0;
        return 0;
    }
    // The clock already includes the work of fork and exec. This part of it was
    // also still unreported when the program started.
    const std::uint64_t base = value_between(updates[0], updates[1], updates[0].time_ns);
    const CpuUpdate& last = updates[updates.size() - 1];

    std::size_t next = 1;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const std::uint64_t time = samples[i].time_ns;
        while (next + 1 < updates.size() && updates[next].time_ns < time) ++next;
        const std::uint64_t cpu =
            time >= last.time_ns ? last.cpu_ns
                                 : value_between(updates[next - 1], updates[next], time);
        samples[i].cpu_ns = cpu - base;
    }
    return last.cpu_ns - base;
}

}  // namespace coreprobe
