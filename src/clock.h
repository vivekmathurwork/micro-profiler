#pragma once

#include <ctime>

#include <cstdint>

namespace coreprobe {

// Nanoseconds on `clock`, or 0 if it cannot be read.
inline std::uint64_t read_clock(clockid_t clock) {
    timespec time{};
    if (clock_gettime(clock, &time) != 0) return 0;
    return static_cast<std::uint64_t>(time.tv_sec) * 1'000'000'000ULL +
           static_cast<std::uint64_t>(time.tv_nsec);
}

inline std::uint64_t now_ns() { return read_clock(CLOCK_MONOTONIC); }

}  // namespace coreprobe
