// Fixed amounts of work for the overhead benchmark. Each mode times its own
// main loop, so process start-up is not part of the result, and prints
// "nanoseconds operations".
#include <sys/mman.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "coreprobe.h"

namespace {

volatile std::uint64_t g_sink;

std::uint64_t mix(std::uint64_t x) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return x;
}

template <typename Work>
int timed(long operations, Work work) {
    const auto start = std::chrono::steady_clock::now();
    work();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    std::printf("%lld %ld\n",
                static_cast<long long>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()),
                operations);
    return 0;
}

// Stays in registers. Only lost core time or a lower clock speed can slow it.
int compute() {
    constexpr long kSteps = 40'000'000;
    return timed(kSteps, [] {
        std::uint64_t x = 88172645463325252ULL;
        for (long i = 0; i < kSteps; ++i) x = mix(x);
        g_sink = x;
    });
}

// Follows a random cycle through 64 MiB. Sensitive to the shared cache and to
// memory bandwidth.
int memory() {
    constexpr long kSteps = 1'000'000;
    std::vector<std::uint32_t> next(16 << 20);
    std::iota(next.begin(), next.end(), 0U);
    std::mt19937_64 random(1);
    for (std::size_t i = next.size() - 1; i > 0; --i) {  // Sattolo: one single cycle
        std::swap(next[i], next[random() % i]);
    }
    return timed(kSteps, [&] {
        std::uint32_t at = 0;
        for (long i = 0; i < kSteps; ++i) at = next[at];
        g_sink = at;
    });
}

// Maps, touches and unmaps memory. The kernel changes the very counters that
// the monitor is reading.
int faults() {
    constexpr long kRounds = 10;
    constexpr std::size_t kBytes = 16 << 20;
    constexpr std::size_t kPage = 4096;
    return timed(kRounds * static_cast<long>(kBytes / kPage), [] {
        for (long round = 0; round < kRounds; ++round) {
            void* memory = mmap(nullptr, kBytes, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (memory == MAP_FAILED) std::abort();
            madvise(memory, kBytes, MADV_NOHUGEPAGE);
            volatile char* bytes = static_cast<char*>(memory);
            for (std::size_t i = 0; i < kBytes; i += kPage) bytes[i] = 1;
            munmap(memory, kBytes);
        }
    });
}

// Publishes in a tight loop: the worst case for the shared cache line.
int publish() {
    constexpr long kUpdates = 20'000'000;
    coreprobe_update(0, 0);  // maps the memory before the clock starts
    return timed(kUpdates, [] {
        for (long i = 0; i < kUpdates; ++i) coreprobe_update(static_cast<std::uint32_t>(i), i);
    });
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "compute") return compute();
    if (mode == "memory") return memory();
    if (mode == "faults") return faults();
    if (mode == "publish") return publish();
    std::fprintf(stderr, "usage: workload compute|memory|faults|publish\n");
    return 2;
}
