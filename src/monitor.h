// The sampling loop, which runs on the monitor's own core.
#pragma once

#include <sys/types.h>

#include <csignal>
#include <cstddef>
#include <cstdint>
#include <string>

#include "coreprobe.h"
#include "samples.h"
#include "target.h"

namespace coreprobe {

// Returns the second field of /proc/<pid>/statm, resident pages. Returns 0 if
// the text is malformed.
std::uint64_t parse_resident_pages(const char* text, std::size_t length);

// Reads resident memory through a file descriptor that stays open.
class MemoryReader {
public:
    explicit MemoryReader(pid_t pid);
    ~MemoryReader();
    MemoryReader(const MemoryReader&) = delete;
    MemoryReader& operator=(const MemoryReader&) = delete;

    // Resident bytes, or 0 once the program's memory is gone.
    std::uint64_t resident_bytes();

private:
    std::uint64_t read_from(int fd) const;
    std::uint64_t switch_to_live_thread();

    pid_t pid_;
    int fd_ = -1;
    std::uint64_t page_size_;
};

struct MonitorOptions {
    std::uint64_t interval_ns = 2000;  // 0 means as fast as possible
    std::uint64_t timeout_ns = 0;      // 0 means no limit
    std::uint64_t max_rss_bytes = 0;   // 0 means no limit
    // Set to a signal number by a signal handler to end the run early.
    const volatile std::sig_atomic_t* interrupt = nullptr;
};

enum class StopReason { kNone, kTimeout, kMemory, kInterrupted };

struct MonitorResult {
    std::uint64_t run_ns = 0;            // from start until the program had fully exited
    std::uint64_t peak_rss_bytes = 0;    // highest value seen
    std::uint64_t iterations = 0;        // times round the loop
    std::uint64_t dropped = 0;           // samples lost because the buffer was full
    std::uint64_t updates_published = 0; // state changes made by the program
    std::uint64_t updates_seen = 0;      // how many of them were observed one by one
    long interruptions = 0;              // times the monitor lost its core

    StopReason stop_reason = StopReason::kNone;
    std::uint64_t rss_at_stop_bytes = 0;  // memory when the decision was made
    std::uint64_t stop_latency_ns = 0;    // from that decision until the memory was gone
};

// Starts the target, samples it until it exits, and kills it if it breaks a limit.
// The CPU time in `samples` is raw until rebuild_cpu_time() has processed it.
MonitorResult monitor(Target& target, coreprobe_shared& shared, SampleBuffer& samples,
                      CpuUpdateBuffer& cpu_updates, const MonitorOptions& options);

}  // namespace coreprobe
