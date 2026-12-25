// Rebuilds a fine-grained CPU time curve from the kernel's coarse updates.
#pragma once

#include <cstdint>

#include "samples.h"

namespace coreprobe {

// Seen from another process, the CPU clock of a running program stands still
// and jumps forward when the scheduler updates its books: at a timer tick (every
// 1 to 10 ms) or when a thread leaves the core.
//
// The program is pinned to one core, so between two updates it can have started
// running at most once, and it then kept running until the second update.
// (Stopping would itself have caused an update.) That is enough to work out the
// value at any time in between:
//
//     cpu(t) = max(previous value, next value - (next time - t))
//
// Replaces the CPU time of every sample and returns the total. `updates` must
// begin with the reading at time 0 and end with the one after the exit.
std::uint64_t rebuild_cpu_time(SampleBuffer& samples, const CpuUpdateBuffer& updates);

}  // namespace coreprobe
