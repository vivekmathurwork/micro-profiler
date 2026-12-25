// A small instrumented program: build a table, sort it, wait for a pretend
// network call, then add everything up. Run it with:
//
//     coreprobe -o phases.csv -- ./phases
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

#include "coreprobe.h"

enum Phase : std::uint32_t { kStartUp = 0, kBuild = 1, kSort = 2, kSum = 3 };

int main() {
    constexpr int kChunks = 40;
    constexpr int kChunkSize = 50'000;
    std::mt19937_64 random(42);
    std::vector<std::uint64_t> table;

    // The custom value counts the items built so far.
    for (int chunk = 0; chunk < kChunks; ++chunk) {
        for (int i = 0; i < kChunkSize; ++i) table.push_back(random());
        coreprobe_update(kBuild, static_cast<std::int64_t>(table.size()));
    }

    coreprobe_phase(kSort);
    std::sort(table.begin(), table.end());

    // Waiting for something else says nothing about this program, so it is
    // left out of the trace.
    coreprobe_pause();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    coreprobe_resume();

    coreprobe_phase(kSum);
    std::uint64_t sum = 0;
    for (int round = 0; round < 10; ++round) {
        for (const std::uint64_t item : table) sum += item ^ (sum >> 7);
    }
    coreprobe_done();

    std::printf("checksum %llu\n", static_cast<unsigned long long>(sum));
    return 0;
}
