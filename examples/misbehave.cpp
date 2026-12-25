// A program that goes wrong on request. The tests use it to provoke the
// profiler, and it is handy for trying the watchdog by hand.
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "coreprobe.h"

namespace {

using Clock = std::chrono::steady_clock;

void burn(std::chrono::milliseconds duration) {
    const auto end = Clock::now() + duration;
    while (Clock::now() < end) {
    }
}

// Touches every page so that the memory really becomes resident.
void* allocate(size_t bytes) {
    void* memory = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) std::abort();
    std::memset(memory, 1, bytes);
    return memory;
}

int usage() {
    std::fprintf(stderr,
                 "usage: misbehave MODE [NUMBER]\n"
                 "  exit CODE       exit with CODE\n"
                 "  crash           dereference a null pointer\n"
                 "  hang            spin forever\n"
                 "  hang-after-done report DONE, then spin forever\n"
                 "  hang-paused     pause recording, then spin forever\n"
                 "  leak            allocate memory without end\n"
                 "  alloc MB        hold MB megabytes for 50 ms, then free them\n"
                 "  burn MS         use the CPU for MS milliseconds\n"
                 "  sleep MS        do nothing for MS milliseconds\n"
                 "  alternate N     N times: 1 ms busy (phase 1), 1 ms asleep (phase 2)\n"
                 "  threads MS      end the main thread, keep a second one busy\n"
                 "  orphan          leave a background process behind\n"
                 "  cpu             print the CPU this runs on\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string mode = argv[1];
    const int number = argc > 2 ? std::atoi(argv[2]) : 0;

    if (mode == "exit") return number;
    if (mode == "crash") {
        volatile int* nowhere = nullptr;
        *nowhere = 1;
    }
    if (mode == "hang") {
        for (;;) burn(std::chrono::seconds(1));
    }
    if (mode == "hang-after-done") {
        coreprobe_done();
        for (;;) burn(std::chrono::seconds(1));
    }
    if (mode == "hang-paused") {
        coreprobe_pause();
        for (;;) burn(std::chrono::seconds(1));
    }
    if (mode == "leak") {
        for (;;) allocate(1 << 20);
    }
    if (mode == "alloc") {
        const size_t bytes = static_cast<size_t>(number) << 20;
        burn(std::chrono::milliseconds(20));
        coreprobe_phase(1);
        void* memory = allocate(bytes);
        coreprobe_phase(2);
        burn(std::chrono::milliseconds(50));
        munmap(memory, bytes);
        coreprobe_phase(3);
        burn(std::chrono::milliseconds(20));
        return 0;
    }
    if (mode == "burn") {
        burn(std::chrono::milliseconds(number));
        return 0;
    }
    if (mode == "sleep") {
        std::this_thread::sleep_for(std::chrono::milliseconds(number));
        return 0;
    }
    if (mode == "alternate") {
        for (int i = 0; i < number; ++i) {
            coreprobe_phase(1);
            burn(std::chrono::milliseconds(1));
            coreprobe_phase(2);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return 0;
    }
    if (mode == "threads") {
        std::thread([number] {
            burn(std::chrono::milliseconds(number));
            std::_Exit(5);
        }).detach();
        pthread_exit(nullptr);
    }
    if (mode == "orphan") {
        const pid_t child = fork();
        if (child == 0) {
            sleep(60);
            _exit(0);
        }
        std::printf("%d\n", static_cast<int>(child));
        return 0;
    }
    if (mode == "cpu") {
        std::printf("%d\n", sched_getcpu());
        return 0;
    }
    return usage();
}
