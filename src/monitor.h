// The sampling loop, which runs on the monitor's own core.
#pragma once

#include <sys/types.h>

#include <csignal>
#include <cstddef>
#include <cstdint>
#include <string>

#include "coreprobe.h"
#include "target.h"

namespace coreprobe {

struct Sample {
    std::uint64_t time_ns;  // since the program started
    std::uint64_t rss_bytes;
    std::uint64_t cpu_ns;   // CPU time used so far, all threads
    std::int64_t value;
    std::uint32_t phase;
    std::uint32_t status;
};
static_assert(sizeof(Sample) == 40, "Sample should have no padding");

// A fixed-size array whose memory is mapped and touched up front, so storing a
// sample never allocates or takes a page fault.
class SampleBuffer {
public:
    explicit SampleBuffer(std::size_t capacity);
    ~SampleBuffer();
    SampleBuffer(const SampleBuffer&) = delete;
    SampleBuffer& operator=(const SampleBuffer&) = delete;

    // Returns false when the buffer is full.
    bool push(const Sample& sample) {
        if (size_ == capacity_) return false;
        data_[size_++] = sample;
        return true;
    }
    std::size_t size() const { return size_; }
    const Sample& operator[](std::size_t i) const { return data_[i]; }

private:
    Sample* data_ = nullptr;
    std::size_t capacity_ = 0;
    std::size_t size_ = 0;
};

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
MonitorResult monitor(Target& target, coreprobe_shared& shared, SampleBuffer& samples,
                      const MonitorOptions& options);

}  // namespace coreprobe
