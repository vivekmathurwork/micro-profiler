// The profiler's side of the shared memory protocol in coreprobe.h.
#pragma once

#include <cstdint>

#include "coreprobe.h"

namespace coreprobe {

struct Snapshot {
    std::uint64_t sequence = 0;
    std::int64_t value = 0;
    std::uint32_t phase = 0;
    std::uint32_t status = COREPROBE_INIT;

    // Every completed update moves the sequence number on by two.
    std::uint64_t updates() const { return sequence / 2; }
};

// Copies a consistent view of the struct into `out`. Returns false, leaving
// `out` alone, if the writer was mid-update on every attempt. The attempts are
// bounded because a program killed mid-update leaves the sequence odd forever.
inline bool read_snapshot(const coreprobe_shared& shared, Snapshot& out) {
    constexpr int kAttempts = 64;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        const std::uint64_t before = __atomic_load_n(&shared.sequence, __ATOMIC_ACQUIRE);
        if (before & 1) continue;
        Snapshot copy;
        copy.sequence = before;
        copy.value = __atomic_load_n(&shared.value, __ATOMIC_RELAXED);
        copy.phase = __atomic_load_n(&shared.phase, __ATOMIC_RELAXED);
        copy.status = __atomic_load_n(&shared.status, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&shared.sequence, __ATOMIC_RELAXED) == before) {
            out = copy;
            return true;
        }
    }
    return false;
}

// Owns one POSIX shared memory object. Its name is removed as soon as it is
// open, so nothing can be left in /dev/shm, however the profiler ends. The
// program under test receives the file descriptor instead of the name.
class SharedTelemetry {
public:
    SharedTelemetry();
    ~SharedTelemetry();
    SharedTelemetry(const SharedTelemetry&) = delete;
    SharedTelemetry& operator=(const SharedTelemetry&) = delete;

    int fd() const { return fd_; }
    coreprobe_shared& data() { return *data_; }

private:
    int fd_ = -1;
    coreprobe_shared* data_ = nullptr;
};

}  // namespace coreprobe
