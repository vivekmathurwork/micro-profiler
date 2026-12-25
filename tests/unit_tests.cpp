// Unit tests. A small check macro keeps the project free of dependencies.
#include <sched.h>

#include <cstdio>
#include <stdexcept>
#include <thread>
#include <vector>

#include "cpu.h"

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
                CHECK(!"left the pinned CPU");
                return;
            }
            std::this_thread::yield();
        }
    }).join();
    CHECK(throws([] { pin_to_cpu(1000); }));
}

int main() {
    test_cpu_list();
    test_cpu_choice();
    test_pinning();
    if (failures == 0) std::printf("all unit tests passed\n");
    return failures == 0 ? 0 : 1;
}
