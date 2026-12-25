#include "monitor.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <system_error>

#include "clock.h"
#include "telemetry.h"

namespace coreprobe {
namespace {

// Tells the CPU that this is a spin loop, which saves power and frees
// resources for the other hyper-thread.
inline void relax_cpu() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
}

long involuntary_switches() {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return usage.ru_nivcsw;
}

StopReason check_limits(const MonitorOptions& options, std::uint64_t elapsed_ns,
                        std::uint64_t rss_bytes) {
    if (options.interrupt != nullptr && *options.interrupt != 0) return StopReason::kInterrupted;
    if (options.max_rss_bytes != 0 && rss_bytes > options.max_rss_bytes) {
        return StopReason::kMemory;
    }
    if (options.timeout_ns != 0 && elapsed_ns >= options.timeout_ns) return StopReason::kTimeout;
    return StopReason::kNone;
}

}  // namespace

SampleBuffer::SampleBuffer(std::size_t capacity) : capacity_(capacity) {
    const std::size_t bytes = capacity * sizeof(Sample);
    void* memory =
        mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        throw std::system_error(errno, std::generic_category(), "cannot allocate the buffer");
    }
    data_ = static_cast<Sample*>(memory);

    // Touch every page now. Huge pages make this much faster where available.
    madvise(memory, bytes, MADV_HUGEPAGE);
    volatile char* bytes_view = static_cast<char*>(memory);
    for (std::size_t offset = 0; offset < bytes; offset += 4096) bytes_view[offset] = 0;
}

SampleBuffer::~SampleBuffer() { munmap(data_, capacity_ * sizeof(Sample)); }

std::uint64_t parse_resident_pages(const char* text, std::size_t length) {
    std::size_t i = 0;
    while (i < length && text[i] != ' ') ++i;
    ++i;
    std::uint64_t pages = 0;
    for (; i < length && text[i] >= '0' && text[i] <= '9'; ++i) {
        pages = pages * 10 + static_cast<std::uint64_t>(text[i] - '0');
    }
    return pages;
}

MemoryReader::MemoryReader(pid_t pid)
    : pid_(pid), page_size_(static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE))) {
    const std::string path = "/proc/" + std::to_string(pid) + "/statm";
    fd_ = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd_ < 0) throw std::system_error(errno, std::generic_category(), path);
}

MemoryReader::~MemoryReader() { close(fd_); }

std::uint64_t MemoryReader::read_from(int fd) const {
    char text[128];
    const ssize_t length = pread(fd, text, sizeof text, 0);
    if (length <= 0) return 0;
    return parse_resident_pages(text, static_cast<std::size_t>(length)) * page_size_;
}

std::uint64_t MemoryReader::resident_bytes() {
    const std::uint64_t bytes = read_from(fd_);
    return bytes != 0 ? bytes : switch_to_live_thread();
}

// /proc/<pid>/statm describes the main thread, and reads zero after that thread
// ends, even if others are still running. Continue with one of those.
std::uint64_t MemoryReader::switch_to_live_thread() {
    const std::string tasks = "/proc/" + std::to_string(pid_) + "/task";
    DIR* directory = opendir(tasks.c_str());
    if (directory == nullptr) return 0;
    std::uint64_t bytes = 0;
    while (const dirent* entry = readdir(directory)) {
        if (entry->d_name[0] == '.') continue;
        const std::string path = tasks + "/" + entry->d_name + "/statm";
        const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        bytes = read_from(fd);
        if (bytes != 0) {
            close(fd_);
            fd_ = fd;
            break;
        }
        close(fd);
    }
    closedir(directory);
    return bytes;
}

MonitorResult monitor(Target& target, coreprobe_shared& shared, SampleBuffer& samples,
                      const MonitorOptions& options) {
    MonitorResult result;
    MemoryReader memory(target.pid());
    const long interruptions_before = involuntary_switches();

    __atomic_store_n(&shared.status, COREPROBE_RUNNING, __ATOMIC_RELEASE);
    target.start();
    const std::uint64_t start = now_ns();

    Snapshot state;
    std::uint64_t next = start;
    std::uint64_t stopped_at = 0;  // when the watchdog fired, or 0
    std::uint64_t gone_at = 0;     // when the program's memory disappeared, or 0
    std::uint32_t recorded_status = COREPROBE_INIT;

    for (;;) {
        const std::uint64_t now = now_ns();
        ++result.iterations;

        const std::uint64_t last_sequence = state.sequence;
        read_snapshot(shared, state);  // keeps the previous state if the writer is busy
        result.updates_seen += state.sequence != last_sequence;

        const std::uint64_t rss = memory.resident_bytes();

        // The limits come first and do not depend on what the program publishes,
        // so a program cannot avoid them by reporting PAUSED or DONE.
        if (stopped_at == 0) {
            result.stop_reason = check_limits(options, now - start, rss);
            if (result.stop_reason != StopReason::kNone) {
                target.kill_group();
                stopped_at = now;
                result.rss_at_stop_bytes = rss;
            }
        }

        if (rss == 0) {
            if (gone_at == 0) gone_at = now;
            if (target.has_exited()) {
                result.run_ns = now_ns() - start;
                break;
            }
        } else {
            gone_at = 0;
            result.peak_rss_bytes = std::max(result.peak_rss_bytes, rss);

            // While paused or done, only the sample that shows the change is kept.
            const bool record =
                state.status == COREPROBE_RUNNING || state.status != recorded_status;
            if (record) {
                recorded_status = state.status;
                const Sample sample{now - start, rss,         target.cpu_ns(),
                                    state.value, state.phase, state.status};
                if (!samples.push(sample)) ++result.dropped;
            }
        }

        // Aim for fixed points in time. After a delay, carry on from now
        // instead of rushing through the samples that were missed.
        next += options.interval_ns;
        std::uint64_t current = now_ns();
        if (current > next) next = current;
        while (current < next) {
            relax_cpu();
            current = now_ns();
        }
    }

    if (stopped_at != 0 && gone_at > stopped_at) result.stop_latency_ns = gone_at - stopped_at;
    read_snapshot(shared, state);
    result.updates_published = state.updates();
    result.interruptions = involuntary_switches() - interruptions_before;
    return result;
}

}  // namespace coreprobe
