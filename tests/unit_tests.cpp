// Unit tests. A small check macro keeps the project free of dependencies.
#include <sched.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <vector>

#include "cpu.h"
#include "cpu_time.h"
#include "monitor.h"
#include "report.h"
#include "telemetry.h"

extern "C" void publish_from_c(uint32_t phase, int64_t value);

using namespace coreprobe;

static int failures = 0;

#define CHECK(condition)                                                      \
    do {                                                                      \
        if (!(condition)) {                                                   \
            std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

template <typename Function>
static bool throws(Function function) {
    try {
        function();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

static void test_cpu_list() {
    CHECK(parse_cpu_list("").empty());
    CHECK((parse_cpu_list("3") == std::vector<int>{3}));
    CHECK((parse_cpu_list("0-2,5,7-8") == std::vector<int>{0, 1, 2, 5, 7, 8}));
}

// CpuInfo fields: id, package, core, allowed, isolated
static void test_cpu_choice() {
    const std::vector<CpuInfo> two = {{0, 0, 0, true, false}, {1, 0, 1, true, false}};
    CpuPair pair = choose_cpus(two, {}, {});
    CHECK(pair.executor == 1 && pair.monitor == 0);  // the program avoids CPU 0

    pair = choose_cpus(two, 0, {});
    CHECK(pair.executor == 0 && pair.monitor == 1);  // explicit choices win

    // Hyper-threads: 0+1 and 2+3 share cores.
    const std::vector<CpuInfo> smt = {{0, 0, 0, true, false},
                                      {1, 0, 0, true, false},
                                      {2, 0, 1, true, false},
                                      {3, 0, 1, true, false}};
    pair = choose_cpus(smt, {}, {});
    CHECK(!pair.shares_core && pair.executor != 0 && pair.monitor != 0);
    CHECK(choose_cpus(smt, 2, 3).shares_core);

    // Two sockets: stay on one, even when that means using CPU 0.
    const std::vector<CpuInfo> sockets = {
        {0, 0, 0, true, false}, {1, 0, 1, true, false}, {2, 1, 0, true, false}};
    pair = choose_cpus(sockets, {}, {});
    CHECK(pair.executor == 1 && pair.monitor == 0);

    // Isolated CPUs are preferred although they are outside the affinity mask.
    const std::vector<CpuInfo> isolated = {{0, 0, 0, true, false},
                                           {1, 0, 1, true, false},
                                           {2, 0, 2, false, true},
                                           {3, 0, 3, false, true}};
    pair = choose_cpus(isolated, {}, {});
    CHECK(pair.executor == 2 && pair.monitor == 3 && pair.isolated);

    CHECK(throws([&] { choose_cpus(two, 1, 1); }));
    CHECK(throws([&] { choose_cpus(two, 9, {}); }));
    CHECK(throws([&] { choose_cpus({two[0]}, {}, {}); }));
}

static void test_pinning() {
    const CpuPair pair = choose_cpus(read_topology(), {}, {});
    std::thread([&] {
        pin_to_cpu(pair.executor);
        for (int i = 0; i < 1000; ++i) {
            if (sched_getcpu() != pair.executor) {
                CHECK(sched_getcpu() == pair.executor);
                return;
            }
            std::this_thread::yield();
        }
    }).join();
    CHECK(throws([] { pin_to_cpu(1000); }));
}

static std::int64_t value_for(std::uint32_t phase) {
    return static_cast<std::int64_t>(phase) * 0x100000001LL;
}

// A pinned child publishes matching pairs as fast as it can while the parent
// reads. One mismatched pair would mean a torn read.
static void test_telemetry_stress() {
    constexpr std::uint32_t kUpdates = 20'000'000;
    const CpuPair cpus = choose_cpus(read_topology(), {}, {});
    SharedTelemetry telemetry;
    setenv(COREPROBE_FD_ENV, std::to_string(telemetry.fd()).c_str(), 1);

    const pid_t child = fork();
    if (child == 0) {
        pin_to_cpu(cpus.executor);
        for (std::uint32_t i = 1; i <= kUpdates; ++i) coreprobe_update(i, value_for(i));
        coreprobe_done();
        _exit(coreprobe_attached() ? 0 : 1);
    }

    long reads = 0, torn = 0, backwards = 0, busy = 0;
    std::thread([&] {
        pin_to_cpu(cpus.monitor);
        Snapshot now;
        std::uint32_t last_phase = 0;
        while (now.status != COREPROBE_DONE && waitpid(child, nullptr, WNOHANG) == 0) {
            for (int i = 0; i < 1000; ++i) {
                if (!read_snapshot(telemetry.data(), now)) {
                    ++busy;
                    continue;
                }
                ++reads;
                torn += now.value != value_for(now.phase);
                backwards += now.phase < last_phase;
                last_phase = now.phase;
            }
        }
    }).join();
    waitpid(child, nullptr, 0);

    Snapshot last;
    CHECK(read_snapshot(telemetry.data(), last));
    CHECK(reads > 1000);
    CHECK(torn == 0);
    CHECK(backwards == 0);
    CHECK(last.phase == kUpdates && last.status == COREPROBE_DONE);
    CHECK(last.updates() == kUpdates + 1ULL);  // nothing lost, plus the final DONE
    std::printf("telemetry stress: %u updates, %ld reads, %ld torn, %ld busy\n", kUpdates, reads,
                torn, busy);
}

static void test_telemetry_basics() {
    unsetenv(COREPROBE_FD_ENV);
    CHECK(!coreprobe_attached());  // not under the profiler: harmless dummy
    publish_from_c(7, -9);         // C and C++ files must share one struct
    CHECK(coreprobe_private_dummy.phase == 7 && coreprobe_private_dummy.value == -9);

    SharedTelemetry telemetry;
    telemetry.data().sequence = 5;  // as left by a program killed mid-update
    Snapshot untouched;
    untouched.phase = 42;
    CHECK(!read_snapshot(telemetry.data(), untouched) && untouched.phase == 42);
}

static void test_statm_parser() {
    const auto parse = [](const char* text) {
        return parse_resident_pages(text, std::strlen(text));
    };
    CHECK(parse("1000 250 30 4 0 60 0\n") == 250);
    CHECK(parse("0 0 0 0 0 0 0\n") == 0);
    CHECK(parse("") == 0);
    CHECK(parse("1000") == 0);
}

static void test_trace_statistics() {
    SampleBuffer samples(6);
    // Fields: time, rss, cpu, value, phase, status
    CHECK(samples.push({0, 10, 0, 0, 1, COREPROBE_RUNNING}));
    CHECK(samples.push({100, 30, 90, 0, 1, COREPROBE_RUNNING}));
    CHECK(samples.push({200, 20, 180, 0, 2, COREPROBE_RUNNING}));
    CHECK(samples.push({300, 99, 270, 0, 2, COREPROBE_PAUSED}));
    CHECK(samples.push({9000, 20, 280, 0, 2, COREPROBE_RUNNING}));
    CHECK(samples.push({9100, 20, 380, 0, 2, COREPROBE_DONE}));
    CHECK(!samples.push({}));  // full

    const auto phases = phase_stats(samples);
    CHECK(phases.size() == 2);
    CHECK(phases.at(1).time_ns == 200 && phases.at(1).cpu_ns == 180);
    CHECK(phases.at(1).peak_rss_bytes == 30 && phases.at(1).samples == 2);
    CHECK(phases.at(2).time_ns == 200 && phases.at(2).cpu_ns == 190);  // without the pause
    CHECK(phases.at(2).peak_rss_bytes == 20);

    const IntervalStats gaps = interval_stats(samples);
    CHECK(gaps.median_ns == 100 && gaps.max_ns == 100);
    CHECK(interval_stats(SampleBuffer(1)).max_ns == 0);
}

static void test_cpu_time_rebuild() {
    // The program runs until 400, sleeps until 700, then runs until 1000. The
    // kernel reports at 400 (it left the core), 900 (a tick) and 1000 (exit).
    // 50 ns had been used before the start, of which only 20 were reported.
    CpuUpdateBuffer updates(4);
    updates.push({0, 20});
    updates.push({400, 450});
    updates.push({900, 650});
    updates.push({1000, 750});

    SampleBuffer samples(6);
    const std::uint64_t expected[][2] = {{0, 0},     {100, 100}, {400, 400},
                                         {600, 400}, {800, 500}, {1000, 700}};
    for (const auto& [time, cpu] : expected) samples.push({time, 1, 0, 0, 0, COREPROBE_RUNNING});
    CHECK(rebuild_cpu_time(samples, updates) == 700);
    for (std::size_t i = 0; i < samples.size(); ++i) CHECK(samples[i].cpu_ns == expected[i][1]);
}

int main() {
    test_telemetry_stress();  // first: it must attach before anything else does
    test_telemetry_basics();
    test_cpu_list();
    test_cpu_choice();
    test_pinning();
    test_statm_parser();
    test_trace_statistics();
    test_cpu_time_rebuild();
    if (failures == 0) std::printf("all unit tests passed\n");
    return failures == 0 ? 0 : 1;
}
